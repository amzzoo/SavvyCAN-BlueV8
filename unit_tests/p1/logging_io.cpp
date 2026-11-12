// Compile the production serializer verbatim, adding only deterministic I/O
// fault boundaries for P1 tests. The application compiles framefileio.cpp directly.
#define BLUEV8_LOGGING_TEST_IO
#include "../../framefileio.cpp"
