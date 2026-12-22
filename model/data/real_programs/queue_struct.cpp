// Array-backed FIFO queue inside a struct.
#include <cstdio>

struct Queue {
    int items[8];
    int head = 0;
    int tail = 0;
};

int main() {
    Queue q;
    for (int v = 1; v <= 5; v++) {
        q.items[q.tail] = v * 2;
        q.tail++;
    }
    int served = 0;
    while (q.head < q.tail - 1) {
        served += q.items[q.head];
        q.head++;
    }
    std::printf("%d\n", served);
    return 0;
}
