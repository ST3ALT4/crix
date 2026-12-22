// Separate-chaining hash map built on Vec<Vec<(key, value)>>.
fn slot(key: i32, n: usize) -> usize {
    (key.rem_euclid(n as i32)) as usize
}

fn main() {
    let n = 5;
    let mut buckets: Vec<Vec<(i32, i32)>> = vec![Vec::new(); n];
    let keys = [12, 7, 22, 5, 17];
    for (i, &k) in keys.iter().enumerate() {
        let s = slot(k, n);
        buckets[s].push((k, i as i32));
    }
    let probe = 22;
    let s = slot(probe, n);
    let mut found = -1;
    for &(k, v) in buckets[s].iter() {
        if k == probe {
            found = v;
        }
    }
    println!("{}", found);
}
