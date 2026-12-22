# Balanced brackets with a list used as a stack.
def balanced(text):
    stack = []
    pairs = {")": "(", "]": "["}
    for ch in text:
        if ch in "([":
            stack.append(ch)
        elif ch in pairs:
            if not stack or stack.pop() != pairs[ch]:
                return False
    return len(stack) == 0


def main():
    ok = balanced("([()])[]")
    print(ok)


main()
