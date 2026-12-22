# Breadth-first search over an adjacency list.
def bfs(adj, start):
    visited = [False] * len(adj)
    order = []
    queue = [start]
    visited[start] = True
    while queue:
        node = queue.pop(0)
        order.append(node)
        for nb in adj[node]:
            if not visited[nb]:
                visited[nb] = True
                queue.append(nb)
    return order


def main():
    adj = [[1, 2], [0, 3], [0, 3], [1, 2, 4], [3]]
    result = bfs(adj, 0)
    print(result)


main()
