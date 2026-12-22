// 53. Maximum Subarray
// input: nums = [-2,1,-3,4,-1,2,1,-5,4]
func maxSubArray(nums []int) int {
	best, sum := nums[0], 0
	for i := 0; i < len(nums); i++ {
		if sum < 0 {
			sum = 0
		}
		sum += nums[i]
		if sum > best {
			best = sum
		}
	}
	return best
}
