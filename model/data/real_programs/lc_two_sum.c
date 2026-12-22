// LeetCode 1 - Two Sum (HashMap variant using open-addressing)
// Also exercises LeetCode 141 - Linked List Cycle (Floyd's algorithm)
// Good test: two distinct DSA topologies in one file
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ── Two Sum via hash map ───────────────────────────────────────────────────
#define HASH_SIZE 128

typedef struct Entry {
    int key;    // value seen
    int val;    // its index
    int used;
} Entry;

Entry table[HASH_SIZE];

void ht_init() { memset(table, 0, sizeof(table)); }

int ht_slot(int key) { return ((key % HASH_SIZE) + HASH_SIZE) % HASH_SIZE; }

void ht_put(int key, int idx) {
    int s = ht_slot(key);
    while (table[s].used && table[s].key != key)
        s = (s + 1) % HASH_SIZE;
    table[s].key  = key;
    table[s].val  = idx;
    table[s].used = 1;
}

int ht_get(int key) {   // returns index or -1
    int s = ht_slot(key);
    int probes = 0;
    while (table[s].used && probes < HASH_SIZE) {
        if (table[s].key == key) return table[s].val;
        s = (s + 1) % HASH_SIZE;
        probes++;
    }
    return -1;
}

void two_sum(int *nums, int n, int target) {
    ht_init();
    for (int i = 0; i < n; i++) {
        int complement = target - nums[i];
        int j = ht_get(complement);
        if (j != -1) {
            printf("Two Sum: [%d, %d]\n", j, i);
            return;
        }
        ht_put(nums[i], i);
    }
    printf("Two Sum: no solution\n");
}

// ── Linked List Cycle Detection (Floyd's) ─────────────────────────────────
struct Node {
    int   data;
    struct Node *next;
};

struct Node *make_node(int d) {
    struct Node *n = malloc(sizeof(struct Node));
    n->data = d;
    n->next = NULL;
    return n;
}

int has_cycle(struct Node *head) {
    struct Node *slow = head;
    struct Node *fast = head;
    while (fast != NULL && fast->next != NULL) {
        slow = slow->next;
        fast = fast->next->next;
        if (slow == fast) return 1;
    }
    return 0;
}

int main(void) {
    // Two Sum: nums=[2,7,11,15], target=9 → [0,1]
    int nums[]  = {2, 7, 11, 15};
    int n       = 4;
    int target  = 9;
    two_sum(nums, n, target);

    // Linked list with a cycle: 1→2→3→4→2 (cycle back to node 2)
    struct Node *a = make_node(1);
    struct Node *b = make_node(2);
    struct Node *c = make_node(3);
    struct Node *d = make_node(4);
    a->next = b;
    b->next = c;
    c->next = d;
    d->next = b;   // cycle

    printf("Has cycle: %s\n", has_cycle(a) ? "true" : "false");

    // No cycle list: 10→20→30→NULL
    struct Node *x = make_node(10);
    struct Node *y = make_node(20);
    struct Node *z = make_node(30);
    x->next = y;
    y->next = z;
    printf("Has cycle (no-cycle list): %s\n", has_cycle(x) ? "true" : "false");

    free(x); free(y); free(z);
    // Note: cyclic list nodes not freed (would loop forever) - intentional
    return 0;
}
