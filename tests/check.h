#ifndef CRIX_TESTS_CHECK_H
#define CRIX_TESTS_CHECK_H

#include <iostream>

// Ends the test function (returning 1) when the condition does not hold.
#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << "  check failed: " #cond " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
      return 1;                                                            \
    }                                                                      \
  } while (0)

#endif // CRIX_TESTS_CHECK_H
