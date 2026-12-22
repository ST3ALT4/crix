// Count lattice paths with a 2-D DP table.
#include <cstdio>

int main() {
    const int R = 4, C = 4;
    int dp[R][C];
    for (int i = 0; i < R; i++) {
        for (int j = 0; j < C; j++) {
            if (i == 0 || j == 0) dp[i][j] = 1;
            else dp[i][j] = dp[i - 1][j] + dp[i][j - 1];
        }
    }
    int answer = dp[R - 1][C - 1];
    std::printf("%d\n", answer);
    return 0;
}
