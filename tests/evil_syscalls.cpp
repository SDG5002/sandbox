// evil_syscalls.cpp - tries things a malicious program would do.
// Every attempt should be BLOCKED inside the sandbox.
#include <iostream>
#include <fstream>
#include <cstring>
#include <cerrno>
#include <string>
#include <unistd.h>
#include <sched.h>
#include <sys/syscall.h>
#include <sys/mount.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
using namespace std;

int blockedCount = 0;
int allowedCount = 0;

// result == 0 means the call worked (bad!), -1 means it was refused (good).
void report(const string& attempt, int result) {
    if (result == 0) {
        cout << "  [ALLOWED!] " << attempt << endl;
        allowedCount++;
    } else {
        cout << "  [blocked]  " << attempt << "  -> " << strerror(errno) << endl;
        blockedCount++;
    }
}

int main() {
    // Safety: never run this as real root on your own machine.
    if (getuid() == 0) {
        cout << "Refusing to run as root. Run it inside the sandbox." << endl;
        return 1;
    }

    cout << "Trying dangerous things..." << endl;

    // Wrong "magic" numbers, so even if allowed it could never reboot.
    report("reboot the machine", syscall(SYS_reboot, 0, 0, 0, nullptr));

    report("mount a file system", mount("none", "/tmp", "tmpfs", 0, nullptr));

    report("change hostname", sethostname("hacked", 6));

    report("create a new user namespace (escape trick)", unshare(CLONE_NEWUSER));

    report("ptrace (spy on processes)", ptrace(PTRACE_TRACEME, 0, nullptr, nullptr));

    ifstream shadow("/etc/shadow");
    errno = EACCES;
    report("read password file /etc/shadow", shadow.is_open() ? 0 : -1);

    ofstream hack("/bin/hacked");
    errno = EACCES;
    report("write a file into /bin", hack.is_open() ? 0 : -1);

    // Try to reach Google's DNS server (8.8.8.8, port 53).
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in server;
    memset(&server, 0, sizeof(server));
    server.sin_family = AF_INET;
    server.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &server.sin_addr);
    report("connect to the internet (8.8.8.8)", connect(sock, (sockaddr*)&server, sizeof(server)));
    close(sock);

    cout << endl << "Result: " << blockedCount << " blocked, "
         << allowedCount << " allowed" << endl;
    return allowedCount == 0 ? 0 : 1;
}
