#include "cpp_selftest.h"
#include "memory.h"

namespace zenox::test {

constexpr int kAnswer = 42;

class Shape {
public:
    virtual ~Shape() = default;
    virtual int area() const = 0;
    virtual const char *name() const = 0;
};

class Rect final : public Shape {
public:
    constexpr Rect(int width, int height) : width_(width), height_(height) {}

    int area() const override { return width_ * height_; }
    const char *name() const override { return "rect"; }

private:
    int width_;
    int height_;
};

template <typename T>
constexpr T clamp(T value, T low, T high)
{
    return value < low ? low : (value > high ? high : value);
}

struct Payload {
    uint32_t magic;
    uint32_t checksum;
};

constexpr uint32_t checksum(uint32_t a, uint32_t b)
{
    return a * 31u + b;
}

} // namespace zenox::test

extern "C" int cpp_selftest(void)
{
    using namespace zenox::test;
    int failures = 0;

    /* Virtual dispatch through a vtable. */
    Rect rect(6, 7);
    Shape *shape = &rect;
    if (shape->area() != kAnswer) {
        failures |= 1 << 0;
    }
    if (shape->name()[0] != 'r') {
        failures |= 1 << 1;
    }

    /* Template instantiation and constexpr evaluation. */
    if (clamp(5, 0, 3) != 3 || clamp(-1, 0, 3) != 0 || clamp(2, 0, 3) != 2) {
        failures |= 1 << 2;
    }
    static_assert(clamp(9, 0, 8) == 8, "constexpr clamp");

    /* Global operator new/delete backed by the kernel heap. */
    mem_stats_t before, after;
    pmm_stats(&before);

    Payload *p = new Payload{0x5A17u, checksum(0x5A17u, 7)};
    if (p == nullptr || p->magic != 0x5A17u || p->checksum != checksum(0x5A17u, 7)) {
        failures |= 1 << 3;
    }
    delete p;

    /* Array new/delete. */
    int *values = new int[4]{1, 2, 3, 4};
    if (values == nullptr || values[0] != 1 || values[3] != 4) {
        failures |= 1 << 4;
    }
    delete[] values;

    /* delete must actually release the allocations through kfree. */
    pmm_stats(&after);
    if (after.heap_total_frees < before.heap_total_frees + 2) {
        failures |= 1 << 5;
    }

    return failures;
}
