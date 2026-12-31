# The second largest number. It is right for this input, but not for every one:
# click "Run in CRIX" to see it run, then "Why does it fail?".
# input: nums = [4,1,7,3]
def second_largest(nums):
    first, second = nums[0], nums[1]
    if second > first:
        first, second = second, first
    for i in range(2, len(nums)):
        if nums[i] > first:
            first, second = nums[i], first
        elif nums[i] > second:
            second = nums[i]
    return second
