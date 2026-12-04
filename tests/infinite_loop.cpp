// infinite_loop.cpp - never finishes. The sandbox time limit kills it.
// Also shows the CPU limit: with --cpu 50 it only gets ~half a core,
// so CPU time is about half of the wall time.
#include <iostream>
using namespace std;

int main() {
    cout << "Starting an infinite loop..." << endl;
    volatile unsigned long counter = 0;   // volatile: compiler can't remove the loop
    while (true) {
        counter = counter + 1;
    }
}
