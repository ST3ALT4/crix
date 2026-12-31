// The largest sum of a subarray (CSES "Maximum Subarray Sum"). With a bug: press "Why does it fail?".
#include <bits/stdc++.h>
using namespace std;

int main() {
    int n;
    cin >> n;
    long long best = 0, sum = 0;
    for (int i = 0; i < n; i++) {
        long long x;
        cin >> x;
        sum = max(0LL, sum + x);
        best = max(best, sum);
    }
    cout << best << "\n";
}
