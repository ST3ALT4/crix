// Array-backed stack: push a few values, pop them back off.
#include <stdio.h>

#define CAP 8

int main(void) {
    int stack[CAP];
    int top = 0;
    for (int v = 1; v <= 5; v++) {
        stack[top] = v * 10;
        top++;
    }
    int popped = 0;
    while (top > 2) {
        top--;
        popped += stack[top];
    }
    printf("popped sum %d, %d left\n", popped, top);
    return 0;
}
