// Ring-buffer queue: enqueue and dequeue through fixed storage.
package main

import "fmt"

func main() {
	buf := make([]int, 6)
	head, tail, count := 0, 0, 0
	for v := 1; v <= 4; v++ {
		buf[tail] = v * 3
		tail = (tail + 1) % len(buf)
		count++
	}
	total := 0
	for count > 1 {
		total += buf[head]
		head = (head + 1) % len(buf)
		count--
	}
	buf[tail] = 99
	tail = (tail + 1) % len(buf)
	count++
	fmt.Println(total, head, tail, count)
}
