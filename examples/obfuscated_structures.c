#include <stdio.h>
#include <stdlib.h>

// Obfuscated linked list: no "Node", no "val", no "next"
struct A {
    int v;
    struct A *z;
};

struct A *make_a(int val) {
    struct A *obj = (struct A *)malloc(sizeof(struct A));
    obj->v = val;
    obj->z = NULL;
    return obj;
}

// Obfuscated binary tree: no "Tree", no "root", no "left", no "right"
struct B {
    int k;
    struct B *p1;
    struct B *p2;
};

struct B *make_b(int val) {
    struct B *obj = (struct B *)malloc(sizeof(struct B));
    obj->k = val;
    obj->p1 = NULL;
    obj->p2 = NULL;
    return obj;
}

int main(void) {
    // 1. Build linked list using 'z' pointer
    struct A *first = make_a(100);
    struct A *second = make_a(200);
    struct A *third = make_a(300);

    first->z = second;
    second->z = third;

    struct A *cur = first;
    int acc = 0;
    while (cur != NULL) {
        acc += cur->v;
        cur = cur->z;
    }
    printf("Total: %d\n", acc);

    // 2. Build binary tree using 'p1' and 'p2' pointers
    struct B *top_node = make_b(50);
    top_node->p1 = make_b(25);
    top_node->p2 = make_b(75);

    printf("Top: %d, p1: %d, p2: %d\n", top_node->k, top_node->p1->k, top_node->p2->k);

    free(top_node->p2);
    free(top_node->p1);
    free(top_node);
    free(third);
    free(second);
    free(first);

    return 0;
}
