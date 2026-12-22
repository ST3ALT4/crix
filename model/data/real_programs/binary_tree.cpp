#include <iostream>

struct TreeNode {
    int val;
    TreeNode* left;
    TreeNode* right;
    TreeNode(int x) : val(x), left(nullptr), right(nullptr) {}
};

TreeNode* insert(TreeNode* root, int val) {
    if (!root) return new TreeNode(val);
    if (val < root->val) {
        root->left = insert(root->left, val);
    } else {
        root->right = insert(root->right, val);
    }
    return root;
}

int max_depth(TreeNode* root) {
    if (!root) return 0;
    int left_h = max_depth(root->left);
    int right_h = max_depth(root->right);
    return 1 + (left_h > right_h ? left_h : right_h);
}

void free_tree(TreeNode* root) {
    if (!root) return;
    free_tree(root->left);
    free_tree(root->right);
    delete root;
}

int main() {
    TreeNode* root = new TreeNode(50);
    root = insert(root, 25);
    root = insert(root, 75);
    root = insert(root, 12);
    root = insert(root, 90);

    int depth = max_depth(root);
    std::cout << "Binary Tree root val=" << root->val 
              << ", left=" << root->left->val 
              << ", right=" << root->right->val 
              << ", depth=" << depth << std::endl;

    free_tree(root);
    return 0;
}
