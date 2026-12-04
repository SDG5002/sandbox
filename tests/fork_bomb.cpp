// fork_bomb.cpp - keeps creating processes until the kernel says no.
// Inside the sandbox, the cgroup "pids" limit stops it quickly.
#include <iostream>
#include <cstring>
#include <cerrno>
#include <unistd.h>
using namespace std;

int main() {
    int created = 0;
    while (true) {
        pid_t pid = fork();

        if (pid == 0) {
            // Child: just sit there and take up a process slot.
            sleep(30);
            return 0;
        }

        if (pid < 0) {
            cout << "fork() failed after creating " << created << " processes: "
                 << strerror(errno) << endl;
            cout << "=> The process limit works!" << endl;
            return 0;   // when PID 1 exits, all its children are killed too
        }

        created++;
        cout << "created process #" << created << endl;

        // Safety stop, in case you run this outside the sandbox.
        if (created >= 300) {
            cout << "Nothing stopped me after 300 processes - no limit is active!" << endl;
            return 1;
        }
    }
}
