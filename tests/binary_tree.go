package main

import "fmt"

type TreeNode struct {
	Val   int
	Left  *TreeNode
	Right *TreeNode
}

func main() {
	root := &TreeNode{Val: 50}
	root.Left = &TreeNode{Val: 25}
	root.Right = &TreeNode{Val: 75}

	rVal := root.Val
	lVal := root.Left.Val
	rightVal := root.Right.Val

	fmt.Printf("Go Binary Tree: root=%d, left=%d, right=%d\n", rVal, lVal, rightVal)
}
