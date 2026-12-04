# mini-sandbox: Quick Start

A short guide: what this sandbox is for, where this kind of tool is used, and how to run it.
For the full details (how it works, code layout, troubleshooting) see [README.md](README.md).

---

## What it does

`mini-sandbox` runs **one untrusted program** inside an isolated, limited environment on Linux, then reports how it ended.

Every run creates a **fresh sandbox**. The program:

- sees only a tiny Alpine Linux folder as `/`, not the host's files
- sees only its own processes (it is PID 1)
- has no network
- runs as the unprivileged user `nobody`, and can never regain root
- cannot make dangerous system calls (reboot, mount, ptrace, kernel modules...)
- is limited in **memory**, **number of processes**, **CPU** and **time**

At the end it prints a verdict:

```
OK · TIME LIMIT EXCEEDED · MEMORY LIMIT EXCEEDED · KILLED BY SIGNAL · EXITED WITH ERROR CODE
```

### In scope

| Feature | How |
|---|---|
| Process, mount, hostname, IPC and network isolation | 5 Linux namespaces |
| File system isolation | `chroot` into Alpine minirootfs |
| Memory / process count / CPU limits | cgroups (v1 and v2) |
| Time limit | parent watches the clock and kills the program |
| No root inside | drop to `nobody` + `no_new_privs` |
| Block dangerous system calls | seccomp filter |
| Report | verdict, wall time, CPU time, peak memory |

### Out of scope

- Running without `sudo` (no user namespace / rootless mode)
- A clean file system per run: the `rootfs/` folder is **shared** between runs, so files written to `/tmp` stay there
- Network access inside the sandbox
- Disk usage and open-file limits
- Container images, layers, or a job queue / service
- Production-grade security: it is a learning project and shares the host kernel

---

## Where this kind of sandbox is used

| Use | Example |
|---|---|
| **Online judges** | Codeforces, LeetCode, HackerRank run submitted code with time/memory limits and give AC / TLE / MLE verdicts |
| **Auto-grading** | Universities running students' assignments safely |
| **Running untrusted code** | Online code editors and playgrounds, plugin systems |
| **CI / build systems** | Running tests in isolation so one job can't affect another |
| **Containers** | Docker, Podman and LXC are built on the same kernel features (namespaces, cgroups, seccomp) |
| **Learning OS concepts** | Processes, memory, scheduling, system calls and protection in one small program |

---

## How to run

### 1. You need Linux

Namespaces, cgroups and seccomp only exist on Linux. On Windows, use **WSL2**:

```powershell
wsl --install      # once, in an admin PowerShell, then restart
wsl                # open a Linux shell
```

In WSL, work inside the Linux file system (for example `~/mini-sandbox`), **not** under `/mnt/c/...`.
The Windows drive doesn't keep the Linux permissions and symlinks the rootfs needs:

```bash
cp -r /mnt/c/path/to/mini-sandbox ~/
cd ~/mini-sandbox
```

### 2. Install the tools (once)

```bash
sudo apt update
sudo apt install g++ make curl libseccomp-dev
```

### 3. Build

```bash
make
```

This compiles `./sandbox`, downloads Alpine Linux (~3 MB) into `rootfs/` the first time,
and compiles the test programs into `rootfs/tests/`.

### 4. Run

```bash
sudo ./demo.sh                                        # all 6 demo tests

sudo ./sandbox @ /tests/hello                         # one program
sudo ./sandbox --mem 50 --time 3 @ /tests/memory_hog  # with limits
sudo ./sandbox @ /bin/sh -c "ps; whoami; ls /"        # shell commands
sudo ./sandbox --time 0 @ /bin/sh                     # interactive shell (type exit)
```

**Format:** `sudo ./sandbox [options] @ <command> [args...]`

Everything after `@` is the program to run. Paths like `/tests/hello` are **inside** `rootfs/`.

### Options

| Option | Meaning | Default |
|---|---|---|
| `--rootfs <dir>` | folder used as `/` | `rootfs` |
| `--mem <MB>` | memory limit | 100 |
| `--pids <N>` | max processes / threads | 20 |
| `--cpu <percent>` | CPU limit, % of one core | 50 |
| `--time <sec>` | time limit (`0` = none) | 5 |
| `--hostname <h>` | hostname inside | `sandbox` |

Any option you leave out uses its default.

### Run your own program

The rootfs is Alpine (musl, not glibc), so compile **statically** and put the binary inside `rootfs/`:

```bash
g++ -static my_program.cpp -o rootfs/tests/my_program
sudo ./sandbox @ /tests/my_program
```

### Clean up

```bash
make clean        # remove ./sandbox and rootfs/tests
make distclean    # also remove the downloaded rootfs
```
