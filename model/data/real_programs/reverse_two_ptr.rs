// Reverse an array in place with two converging indices.
fn main() {
    let mut arr = vec![1, 2, 3, 4, 5, 6, 7];
    let mut left = 0;
    let mut right = arr.len() - 1;
    while left < right {
        let tmp = arr[left];
        arr[left] = arr[right];
        arr[right] = tmp;
        left += 1;
        right -= 1;
    }
    let first = arr[0];
    println!("{} {:?}", first, arr);
}
