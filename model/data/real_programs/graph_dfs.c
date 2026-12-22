// Depth-first search over graph nodes that point at their neighbours.
#include <stdio.h>
#include <stdlib.h>

struct Vertex {
    int id;
    int degree;
    struct Vertex *adj[3];
};

static int visited[5];

void dfs(struct Vertex *v, int *count) {
    visited[v->id] = 1;
    (*count)++;
    for (int k = 0; k < v->degree; k++) {
        if (!visited[v->adj[k]->id]) dfs(v->adj[k], count);
    }
}

int main(void) {
    struct Vertex nodes[5];
    for (int i = 0; i < 5; i++) { nodes[i].id = i; nodes[i].degree = 0; }
    int edges[6][2] = {{0, 1}, {0, 2}, {1, 3}, {2, 3}, {3, 4}, {4, 0}};
    for (int e = 0; e < 6; e++) {
        struct Vertex *a = &nodes[edges[e][0]];
        struct Vertex *b = &nodes[edges[e][1]];
        a->adj[a->degree++] = b;
    }
    int count = 0;
    dfs(&nodes[0], &count);
    printf("%d\n", count);
    return 0;
}
