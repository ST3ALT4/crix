// 3. Longest Substring Without Repeating Characters
// input: s = "abcabcbb"
class Solution {
public:
    int lengthOfLongestSubstring(string s) {
        unordered_set<char> seen;
        int best = 0, l = 0;
        for (int r = 0; r < s.size(); r++) {
            while (seen.count(s[r])) {
                seen.erase(s[l]);
                l++;
            }
            seen.insert(s[r]);
            best = max(best, r - l + 1);
        }
        return best;
    }
};
