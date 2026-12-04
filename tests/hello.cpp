// hello.cpp - shows what the world looks like from inside the sandbox.
#include <iostream>
#include <unistd.h>
#include <dirent.h>
using namespace std;

int main() {
    char hostname[100];
    gethostname(hostname, sizeof(hostname));

    cout << "Hello from inside the sandbox!" << endl;
    cout << "  My PID    : " << getpid() << "   (1 = I think I'm the first process)" << endl;
    cout << "  Hostname  : " << hostname << endl;
    cout << "  User ID   : " << getuid() << "   (65534 = nobody, not root)" << endl;

    cout << "  Files in / :";
    DIR* dir = opendir("/");
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        string name = entry->d_name;
        if (name != "." && name != "..") {
            cout << " " << name;
        }
    }
    closedir(dir);
    cout << endl;
    return 0;
}
