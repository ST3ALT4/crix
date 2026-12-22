# N-ary tree with a child list; sum values depth-first.
class TreeNode:
    def __init__(self, val):
        self.val = val
        self.children = []


def total(node):
    s = node.val
    for child in node.children:
        s += total(child)
    return s


def main():
    root = TreeNode(1)
    for v in (2, 3, 4):
        root.children.append(TreeNode(v))
    root.children[0].children.append(TreeNode(5))
    root.children[0].children.append(TreeNode(6))
    answer = total(root)
    print(answer)


main()
