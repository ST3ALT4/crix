use std::cell::RefCell;
use std::rc::Rc;

struct ListNode {
    val: i32,
    next: Option<Box<ListNode>>,
}

struct TreeNode {
    val: i32,
    left: Option<Rc<RefCell<TreeNode>>>,
    right: Option<Rc<RefCell<TreeNode>>>,
}

fn main() {
    let rows: Vec<Vec<i32>> = vec![vec![1, 2], vec![3]];
    let head = Some(Box::new(ListNode { val: 1, next: Some(Box::new(ListNode { val: 2, next: None })) }));
    let left = Rc::new(RefCell::new(TreeNode { val: 3, left: None, right: None }));
    let root = Some(Rc::new(RefCell::new(TreeNode { val: 5, left: Some(left.clone()), right: None })));
    let mut sum = rows[0][0];
    sum += head.as_ref().unwrap().val;
    sum += root.as_ref().unwrap().borrow().val;
    println!("{}", sum);
}
