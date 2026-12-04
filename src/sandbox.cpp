// =====================================================================
//  mini-sandbox : run an untrusted program safely on Linux
//
//  Usage:  sudo ./sandbox [options] @ <command> [args...]
//  Example: sudo ./sandbox --mem 50 --time 3 @ /tests/hello
//
//  What it does (in order):
//    1. Creates a cgroup        -> limits memory, number of processes, CPU
//    2. clone() a child process -> in NEW namespaces (PID, mount, hostname,
//                                  IPC, network) so it sees its own world
//    3. Child: chroot into a tiny Linux folder (Alpine) -> can't see host files
//    4. Child: mounts its own /proc, drops root, turns on seccomp
//                                  (blocks dangerous system calls)
//    5. Child: exec() the user's program
//    6. Parent: watches the clock, kills the program if it runs too long,
//               then prints a report (like an online judge)
// =====================================================================

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>
#include <iomanip>       // setprecision
#include <cstring>
#include <cerrno>
#include <cstdlib>

#include <sched.h>         // clone() and CLONE_* flags
#include <unistd.h>        // pipe, read, write, chroot, chdir, execvp, setuid
#include <signal.h>        // kill, SIGKILL
#include <sys/wait.h>      // wait4, WIFEXITED ...
#include <sys/mount.h>     // mount
#include <sys/stat.h>      // mkdir, stat
#include <sys/resource.h>  // struct rusage (CPU time used)
#include <sys/prctl.h>     // prctl
#include <grp.h>           // setgroups
#include <seccomp.h>       // libseccomp (system call filter)

using namespace std;

// ---------------------------------------------------------------------
//  Settings (filled from the command line)
// ---------------------------------------------------------------------
struct Settings {
    string rootfs = "rootfs";      // folder that becomes "/" for the program
    vector<string> command;        // program + its arguments
    int memoryMB = 100;            // max RAM in MB
    int maxProcesses = 20;         // max number of processes/threads
    int cpuPercent = 50;           // max CPU usage (% of one core)
    int timeLimitSeconds = 5;      // max wall-clock time (0 = no limit)
    string hostname = "sandbox";   // hostname the program will see
};

// Global variables. clone() (without CLONE_VM) gives the child its own
// COPY of these, just like fork(), so both sides can read them.
Settings settings;
int syncPipe[2];   // parent -> child "you can start now" signal

const int NOBODY_ID = 65534;   // the "nobody" user/group on Linux

// ---------------------------------------------------------------------
//  Small helper functions
// ---------------------------------------------------------------------

// Write a string into a file. Returns true on success.
// (cgroup settings are just files, so this is how we set limits.)
bool writeFile(const string& path, const string& value) {
    ofstream file(path);
    //ofstream stands for output file stream. It's the C++ class for writing to a file, the same way cout writes to the screen.
    if (!file) {
        return false;
    }
    file << value;
    file.close();          // close now so a write error shows up in fail()
    return !file.fail();
}

// Read a whole file into a string ("" if it can't be read).
string readFile(const string& path) {
    ifstream file(path);

    if (!file) {
        return "";
    }
    stringstream buffer;

    buffer << file.rdbuf();

    return buffer.str();
}

// Files like memory.events look like:   
// low 0
// nhigh 0
// noom_kill 1

// This returns the number written after `key`, or -1 if not found.
long long findValue(const string& text, const string& key) {
    stringstream input(text);
    string name;
    long long value;
    while (input >> name >> value) {
        if (name == key) {
            return value;
        }
    }
    return -1;
}

// Read a file that contains just one number (-1 if missing).
long long readNumber(const string& path) {
    string text = readFile(path);
    if (text.empty()) {
        return -1;
    }
    return atoll(text.c_str());
}

//STAT

//Linux provides a structure called stat.

//It stores information about a file or directory, such as:
//- File type
//- File permissions
//- File size
//- Modification time
//If the path exists and can be accessed, stat() returns 0.

bool folderExists(const string& path) {
    struct stat info;
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

double secondsSince(chrono::steady_clock::time_point start) {
    chrono::duration<double> passed = chrono::steady_clock::now() - start;
    return passed.count();
}

// =====================================================================
//  PART 1 : CGROUPS  (resource limits)
//
//  A cgroup is a folder under /sys/fs/cgroup. We write limits into files
//  inside it, then put our process ID into it. The kernel enforces the
//  limits for that process and ALL its children.
//
//  Linux has two versions:
//    v2 (modern, one folder)       : /sys/fs/cgroup/<name>/
//    v1 (older, one folder per controller):
//        /sys/fs/cgroup/memory/<name>/, /sys/fs/cgroup/pids/<name>/ ...
//  We support both.
// =====================================================================

bool cgroupV2 = false;
string memoryCgroupDir;          // where memory files live (for the report)
vector<string> cgroupDirs;       // every folder we created (to delete later)

void warnIfFailed(bool ok, const string& what) {
    if (!ok) {
        cout << "[sandbox] WARNING: could not set " << what
             << " (" << strerror(errno) << "), continuing without it" << endl;
    }
}

void setupCgroups() {
    string name = "mini_sandbox_" + to_string(getpid());

    struct stat info;

    cgroupV2 = (stat("/sys/fs/cgroup/cgroup.controllers", &info) == 0);

    long long memoryBytes = (long long)settings.memoryMB * 1024 * 1024;
    int period = 100000;                             // 100 ms (microseconds)
    int quota = settings.cpuPercent * period / 100;  // allowed CPU per period

    if (cgroupV2) {
        // Allow child cgroups to use these controllers.
        writeFile("/sys/fs/cgroup/cgroup.subtree_control", "+memory");
        writeFile("/sys/fs/cgroup/cgroup.subtree_control", "+pids");
        writeFile("/sys/fs/cgroup/cgroup.subtree_control", "+cpu");

        string dir = "/sys/fs/cgroup/" + name;
        mkdir(dir.c_str(), 0755);
        cgroupDirs.push_back(dir);
        memoryCgroupDir = dir;

        warnIfFailed(writeFile(dir + "/memory.max", to_string(memoryBytes)), "memory limit");
        writeFile(dir + "/memory.swap.max", "0");   // no swap (Swapping with the Disk ) : hit the limit for real
        warnIfFailed(writeFile(dir + "/pids.max", to_string(settings.maxProcesses)), "process limit");
        warnIfFailed(writeFile(dir + "/cpu.max", to_string(quota) + " " + to_string(period)), "CPU limit");
    } else {
        string memDir = "/sys/fs/cgroup/memory/" + name;
        string pidsDir = "/sys/fs/cgroup/pids/" + name;
        string cpuDir = "/sys/fs/cgroup/cpu/" + name;

        mkdir(memDir.c_str(), 0755);
        mkdir(pidsDir.c_str(), 0755);
        mkdir(cpuDir.c_str(), 0755);
        cgroupDirs.push_back(memDir);
        cgroupDirs.push_back(pidsDir);
        cgroupDirs.push_back(cpuDir);
        memoryCgroupDir = memDir;

        warnIfFailed(writeFile(memDir + "/memory.limit_in_bytes", to_string(memoryBytes)), "memory limit");
        writeFile(memDir + "/memory.memsw.limit_in_bytes", to_string(memoryBytes));  // RAM+swap (may not exist)
        warnIfFailed(writeFile(pidsDir + "/pids.max", to_string(settings.maxProcesses)), "process limit");
        writeFile(cpuDir + "/cpu.cfs_period_us", to_string(period));
        warnIfFailed(writeFile(cpuDir + "/cpu.cfs_quota_us", to_string(quota)), "CPU limit");
    }
}

// Put a process into our cgroup(s).
void addToCgroups(pid_t pid) {
    for (const string& dir : cgroupDirs) {
        warnIfFailed(writeFile(dir + "/cgroup.procs", to_string(pid)), "cgroup for " + dir);
    }
}

// How many times did the kernel kill something for using too much memory?

//================================
//memory.events file :
//low 0
//high 0
//max 15
//oom 3
//oom_kill 2
//oom_group_kill 0
//=================================

long long getOomKillCount() {
    if (cgroupV2) {
        return findValue(readFile(memoryCgroupDir + "/memory.events"), "oom_kill");
    }
    return findValue(readFile(memoryCgroupDir + "/memory.oom_control"), "oom_kill");
}


// Highest memory usage seen (bytes), or -1 if the kernel doesn't report it.
long long getPeakMemory() {
    if (cgroupV2) {
        return readNumber(memoryCgroupDir + "/memory.peak");
    }
    return readNumber(memoryCgroupDir + "/memory.max_usage_in_bytes");
}

// Delete the cgroup folders. A cgroup can only be removed once it has no
// processes left, so we retry a few times while the kernel cleans up.
void cleanupCgroups() {
    for (const string& dir : cgroupDirs) {
        for (int attempt = 0; attempt < 20; attempt++) {
            if (rmdir(dir.c_str()) == 0) {
                break;
            }
            usleep(50000);   // 50 ms
        }
    }
}

// =====================================================================
//  PART 2 : SECCOMP  (block dangerous system calls)
//
//  Every time the program asks the kernel for something (open a file,
//  create a process, reboot...) it makes a "system call". Seccomp lets
//  us install a filter: for the calls below the kernel answers
//  "EPERM - operation not permitted" instead of doing them.
// =====================================================================

bool applySeccomp() {
    // Default action: ALLOW everything that is not in our list.
    scmp_filter_ctx filter = seccomp_init(SCMP_ACT_ALLOW);
    if (filter == nullptr) {
        return false;
    }

    vector<int> blockedCalls = {
        SCMP_SYS(reboot),          // restart / power off the machine
        SCMP_SYS(kexec_load),      // load a new kernel
        SCMP_SYS(init_module),     // load kernel modules (drivers)
        SCMP_SYS(finit_module),
        SCMP_SYS(delete_module),
        SCMP_SYS(mount),           // mount / unmount file systems
        SCMP_SYS(umount2),
        SCMP_SYS(pivot_root),      // change the root folder
        SCMP_SYS(chroot),
        SCMP_SYS(unshare),         // create new namespaces (escape tricks)
        SCMP_SYS(setns),           // join other namespaces
        SCMP_SYS(ptrace),          // spy on / control other processes
        SCMP_SYS(process_vm_readv),   // read another process's memory
        SCMP_SYS(process_vm_writev),  // write another process's memory
        SCMP_SYS(sethostname),     // change hostname
        SCMP_SYS(setdomainname),
        SCMP_SYS(swapon),          // play with swap
        SCMP_SYS(swapoff),
        SCMP_SYS(settimeofday),    // change the system clock
        SCMP_SYS(clock_settime),
        SCMP_SYS(bpf),             // load programs into the kernel
        SCMP_SYS(perf_event_open), // performance counters (info leaks)
        SCMP_SYS(keyctl),          // kernel keyring
        SCMP_SYS(add_key),
        SCMP_SYS(request_key),
        SCMP_SYS(acct),            // process accounting
    };

    for (int call : blockedCalls) {
        seccomp_rule_add(filter, SCMP_ACT_ERRNO(EPERM), call, 0);
    }

    int result = seccomp_load(filter);   // the filter is active from now on
    seccomp_release(filter);
    return result == 0;
}

// =====================================================================
//  PART 3 : THE CHILD  (runs inside the new namespaces)
// =====================================================================

int childError(const string& step) {
    //cerr is unbuffered unlike cout, So output comes immediately
    //[sandbox] child setup failed at 'chroot': No such file or directory

    cerr << "[sandbox] child setup failed at '" << step << "': "
         << strerror(errno) << endl;
    return 1;
}

int childMain(void* /* unused */) {
    // Step 1: wait until the parent has put us into the cgroup.
    //         (Otherwise we could start running BEFORE the limits apply.)


    close(syncPipe[1]);//closing write end 
    char signalByte;


    if (read(syncPipe[0], &signalByte, 1) != 1) {
        return childError("waiting for parent");
    }

    close(syncPipe[0]);

    // Step 2: our own hostname (UTS namespace -> host is not affected).
    if (sethostname(settings.hostname.c_str(), settings.hostname.size()) != 0) {
        return childError("sethostname");
    }

    // Step 3: make all mounts private, so mounts we do here never show up
    //         on the host (mount namespace).
    if (mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) != 0) {

        return childError("make mounts private");
    }

    // Step 4: change the root folder. After this, "/" means the rootfs
    //         folder and the program cannot see any host files.
    if (chroot(settings.rootfs.c_str()) != 0) {
        return childError("chroot");
    }
    if (chdir("/") != 0) {
        return childError("chdir");
    }

    // Step 5: mount a fresh /proc. Because we are in a new PID namespace,
    //         `ps` will only show processes inside the sandbox.


    mkdir("/proc", 0555);

    //r-xr-xr-x	read-only folders like /proc


    if (mount("proc", "/proc", "proc", 0, nullptr) != 0) {
        return childError("mount /proc");
    }

    // Step 6: stop being root. Become the "nobody" user.
    //         Order matters: groups -> group id -> user id.
    if (setgroups(0, nullptr) != 0) {
        return childError("setgroups");
    }
    if (setgid(NOBODY_ID) != 0) {
        return childError("setgid");
    }
    if (setuid(NOBODY_ID) != 0) {
        return childError("setuid");
    }

    // Step 7: the program (and its children) can never gain new
    //         privileges, e.g. through setuid binaries like `sudo`.
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        return childError("no_new_privs");
    }

    // Step 8: turn on the system call filter.
    if (!applySeccomp()) {
        return childError("seccomp");
    }

    // Step 9: clean environment variables (don't leak the host's ones).
    clearenv();
    setenv("PATH", "/bin:/usr/bin:/sbin:/usr/sbin:/tests", 1);
    setenv("HOME", "/tmp", 1);
    setenv("PS1", "sandbox$ ", 1);

    // Step 10: replace ourselves with the user's program.
    vector<char*> args;
    for (string& part : settings.command) {
        args.push_back(&part[0]);
    }
    args.push_back(nullptr);   // execvp needs a NULL at the end
    

    //args.data() is essentially equal to &args[0] pointer to first element 
    //int execvp(const char *file, char *const argv[]);
    
    // args[0]     → "ls"
    // args.data() → ["ls", "-l", "/tmp", nullptr]


    execvp(args[0], args.data());

    // We only get here if execvp failed.

    //In Unix/Linux shell conventions:
    //- 127 → Command not found.
    //- 126 → Command found, but cannot be executed (for example, permission denied).


    cerr << "[sandbox] could not run '" << settings.command[0] << "': "
         << strerror(errno) << endl;

    
    return 127;
}

// =====================================================================
//  PART 4 : THE PARENT  (command line, start child, watch, report)
// =====================================================================

void printUsage() {
    cout << "Usage: sudo ./sandbox [options] @ <command> [args...]\n"
         << "\n"
         << "Options:\n"
         << "  --rootfs <dir>   folder used as / for the program (default: rootfs)\n"
         << "  --mem <MB>       memory limit in MB               (default: 100)\n"
         << "  --pids <N>       max number of processes          (default: 20)\n"
         << "  --cpu <percent>  CPU limit, % of one core         (default: 50)\n"
         << "  --time <sec>     time limit in seconds, 0 = none  (default: 5)\n"
         << "  --hostname <h>   hostname inside the sandbox      (default: sandbox)\n"
         << "\n"
         << "Examples:\n"
         << "  sudo ./sandbox @ /tests/hello\n"
         << "  sudo ./sandbox --mem 50 @ /tests/memory_hog\n"
         << "  sudo ./sandbox --time 0 @ /bin/sh        (interactive shell)\n";
}

bool parseArguments(int argc, char* argv[]) {

   //EX. sudo ./sandbox --rootfs ./rootfs --mem 64 --time 5 @ /bin/sh -c "echo hi"


    // argv ──► [0] ──► "./sandbox\0"
    //          [1] ──► "--rootfs\0"
    //          [2] ──► "./rootfs\0"
    //          ...
    //          [10]──► "echo hi\0"
    //          [11]──► NULL


    for (int i = 1; i < argc; i++) {
        string option = argv[i];

        // Everything after "@" is the command to run.
        if (option == "@") {
            for (int j = i + 1; j < argc; j++) {
                settings.command.push_back(argv[j]);
            }
            break;
        }

        if (option == "--help" || option == "-h") {
            return false;
        }

        // All other options need a value after them.
        if (i + 1 >= argc) {
            cerr << "Missing value for " << option << endl;
            return false;
        }
        string value = argv[i + 1];
        i++;

        if (option == "--rootfs") {
            settings.rootfs = value;
        } else if (option == "--mem") {
            settings.memoryMB = atoi(value.c_str());
        } else if (option == "--pids") {
            settings.maxProcesses = atoi(value.c_str());
        } else if (option == "--cpu") {
            settings.cpuPercent = atoi(value.c_str());
        } else if (option == "--time") {
            settings.timeLimitSeconds = atoi(value.c_str());
        } else if (option == "--hostname") {
            settings.hostname = value;
        } else {
            cerr << "Unknown option: " << option << endl;
            return false;
        }
    }

    if (settings.command.empty()) {
        cerr << "No command given. Put it after @" << endl;
        return false;
    }
    if (settings.memoryMB <= 0 || settings.maxProcesses <= 0 ||
        settings.cpuPercent <= 0 || settings.timeLimitSeconds < 0) {
        cerr << "Limits must be positive numbers" << endl;
        return false;
    }
    return true;
}

void printSettings() {
    cout << "[sandbox] rootfs   : " << settings.rootfs << "\n"
         << "[sandbox] command  :";
    for (const string& part : settings.command) {
        cout << " " << part;
    }
    cout << "\n"
         << "[sandbox] limits   : memory " << settings.memoryMB << " MB, "
         << settings.maxProcesses << " processes, "
         << settings.cpuPercent << "% CPU, ";
    if (settings.timeLimitSeconds == 0) {
        cout << "no time limit";
    } else {
        cout << settings.timeLimitSeconds << " s";
    }
    cout << "\n[sandbox] ---------------- program output ----------------" << endl;
}




int main(int argc, char* argv[]) {
    if (!parseArguments(argc, argv)) {
        printUsage();
        return 1;
    }

    // Namespaces, chroot and cgroups all need root.
    if (getuid() != 0) {
        cerr << "Please run with sudo (creating namespaces and cgroups needs root)." << endl;
        return 1;
    }

    if (!folderExists(settings.rootfs)) {
        cerr << "Root folder '" << settings.rootfs << "' not found. "
             << "Run ./setup_rootfs.sh (or make) first." << endl;
        return 1;
    }

    // chroot() needs an absolute path once we are inside the child.
    char* fullPath = realpath(settings.rootfs.c_str(), nullptr);
    settings.rootfs = fullPath;
    free(fullPath);//releasing memory as kalloc is internally used while doing realPath

    printSettings();

    if (pipe(syncPipe) != 0) {
        perror("pipe");
        return 1;
    }

    setupCgroups();

    // clone() needs a stack for the child. Stacks grow DOWN on x86/ARM,
    // so we pass the END (top) of the memory block.
    const int STACK_SIZE = 1024 * 1024;   // 1 MB
    char* stack = new char[STACK_SIZE];
    char* stackTop = stack + STACK_SIZE;

    int flags = CLONE_NEWPID     // own process IDs  (program becomes PID 1)
              | CLONE_NEWNS      // own mounts
              | CLONE_NEWUTS     // own hostname
              | CLONE_NEWIPC     // own shared memory / message queues
              | CLONE_NEWNET     // own network (empty -> no internet)
              | SIGCHLD;         // tell us (parent) when the child exits

    cout.flush();   // otherwise the child gets a copy of unprinted text
    pid_t childPid = clone(childMain, stackTop, flags, nullptr);
    if (childPid == -1) {
        perror("clone");
        cleanupCgroups();
        delete[] stack;
        return 1;
    }

    // Put the child into the cgroup, THEN tell it to continue.
    close(syncPipe[0]);
    addToCgroups(childPid);
    if (write(syncPipe[1], "x", 1) != 1) {
        perror("write to child");
    }
    close(syncPipe[1]);

    // ----- Watch the child until it ends or runs out of time -----
    auto startTime = chrono::steady_clock::now();
    int status = 0;
    struct rusage usage;
    memset(&usage, 0, sizeof(usage));
    bool timedOut = false;

    while (true) {
        // WNOHANG = don't block, just check if it has finished.
        pid_t result = wait4(childPid, &status, WNOHANG, &usage);
        if (result == childPid) {
            break;   // finished
        }
        if (result == -1) {
            perror("wait4");
            break;
        }

        if (settings.timeLimitSeconds > 0 &&
            secondsSince(startTime) >= settings.timeLimitSeconds) {
            // Killing PID 1 of a PID namespace kills EVERY process inside it.
            kill(childPid, SIGKILL);
            wait4(childPid, &status, 0, &usage);
            timedOut = true;
            break;
        }

        usleep(10000);   // check again in 10 ms
    }

    double wallTime = secondsSince(startTime);
    double cpuTime = usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6
                   + usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1e6;
    long long oomKills = getOomKillCount();
    long long peakMemory = getPeakMemory();

    // ----- Decide the verdict (like an online judge) -----
    string verdict;
    int exitCode = 0;
    if (timedOut) {
        verdict = "TIME LIMIT EXCEEDED";
        exitCode = 124;
    } else if (oomKills > 0) {
        verdict = "MEMORY LIMIT EXCEEDED";
        exitCode = 137;
    } else if (WIFEXITED(status)) {
        exitCode = WEXITSTATUS(status);
        if (exitCode == 0) {
            verdict = "OK (exited normally)";
        } else {
            verdict = "EXITED WITH ERROR CODE " + to_string(exitCode);
        }
    } else if (WIFSIGNALED(status)) {
        int sig = WTERMSIG(status);
        verdict = "KILLED BY SIGNAL " + to_string(sig) + " (" + strsignal(sig) + ")";
        exitCode = 128 + sig;
    }

    cout << fixed << setprecision(3);   // show 3 digits after the dot
    cout << "[sandbox] ---------------------------------------------------\n"
         << "[sandbox] verdict  : " << verdict << "\n"
         << "[sandbox] wall time: " << wallTime << " s\n"
         << "[sandbox] CPU time : " << cpuTime << " s\n";
    if (peakMemory >= 0) {
        cout << setprecision(1)
             << "[sandbox] peak RAM : " << peakMemory / (1024.0 * 1024.0) << " MB\n";
    }
    cout.flush();

    cleanupCgroups();
    delete[] stack;
    return exitCode;
}
