// Host C++ exceptions: thrown, unwound through a frame with a destructor,
// caught by type. Witchbrew's native/ depends on them.
#include <stdexcept>
#include <string>
static int unwound;
struct Mark { ~Mark() { unwound++; } };
__attribute__((noinline)) static void deep(int n) {
    Mark m;
    if (!n) throw std::runtime_error("thrown");
    deep(n - 1);
}
extern "C" int cxx_throws(void) {
    try {
        deep(3);
    } catch (const std::logic_error&) {
        return 1;
    } catch (const std::exception& e) {
        return std::string(e.what()) != "thrown" || unwound != 4;
    }
    return 2;
}
