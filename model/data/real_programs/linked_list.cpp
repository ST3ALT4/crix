#include <iostream>

struct ListNode {
    int val;
    ListNode* next;
    ListNode(int x) : val(x), next(nullptr) {}
};

int main() {
    ListNode* head = new ListNode(10);
    head->next = new ListNode(20);
    head->next->next = new ListNode(30);
    head->next->next->next = new ListNode(40);

    int sum = 0;
    ListNode* curr = head;
    while (curr != nullptr) {
        sum += curr->val;
        curr = curr->next;
    }

    std::cout << "Linked list sum: " << sum << std::endl;

    while (head != nullptr) {
        ListNode* tmp = head;
        head = head->next;
        delete tmp;
    }
    return 0;
}
