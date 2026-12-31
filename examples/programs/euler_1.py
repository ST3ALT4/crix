# Project Euler 1, for numbers below 20: a small limit shows every step.
limit = 20
total = 0
for n in range(limit):
    if n % 3 == 0 or n % 5 == 0:
        total += n
print(total)
