# Reverse a singly linked list with prev / cur / nxt pointers.
class ListNode:
    def __init__(self, val, nxt=None):
        self.val = val
        self.next = nxt


def main():
    head = None
    for v in (4, 3, 2, 1):
        head = ListNode(v, head)
    prev = None
    cur = head
    while cur:
        nxt = cur.next
        cur.next = prev
        prev = cur
        cur = nxt
    head = prev
    print(head.val)


main()
