#[derive(Debug)]
struct TreeNode {
    val: i32,
    left: Option<Box<TreeNode>>,
    right: Option<Box<TreeNode>>,
}

impl TreeNode {
    fn new(val: i32) -> Self {
        TreeNode { val, left: None, right: None }
    }
}

fn main() {
    let mut root = TreeNode::new(50);
    root.left = Some(Box::new(TreeNode::new(25)));
    root.right = Some(Box::new(TreeNode::new(75)));

    let r_val = root.val;
    let l_val = root.left.as_ref().map(|n| n.val).unwrap_or(0);
    let right_val = root.right.as_ref().map(|n| n.val).unwrap_or(0);

    println!("Rust Binary Tree: root={}, left={}, right={}", r_val, l_val, right_val);
}
