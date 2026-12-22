// Binary search tree insert and lookup.
package main

import "fmt"

type Node struct {
	Key         int
	Left, Right *Node
}

func insert(root *Node, key int) *Node {
	if root == nil {
		return &Node{Key: key}
	}
	if key < root.Key {
		root.Left = insert(root.Left, key)
	} else {
		root.Right = insert(root.Right, key)
	}
	return root
}

func main() {
	var root *Node
	for _, k := range []int{8, 3, 10, 1, 6} {
		root = insert(root, k)
	}
	cur := root
	steps := 0
	for cur != nil && cur.Key != 6 {
		if 6 < cur.Key {
			cur = cur.Left
		} else {
			cur = cur.Right
		}
		steps++
	}
	fmt.Println(steps)
}
