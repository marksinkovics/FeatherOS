// Fixture for the value formatter tests: one global of each type, laid out by our libcxx.
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct Point
{
    int x;
    int y;
};
struct Base
{
    int id;
};
struct Derived : Base
{
    double weight;
};
struct Flags
{
    unsigned low : 3;
    int signed_field : 5;
    int whole;
};
struct Mixed
{
    int kind;
    union
    {
        int as_int;
        float as_float;
    };
    struct
    {
        int left;
        int right;
    };
};
enum class Mode : unsigned char
{
    Off,
    On
};
struct Holder
{
    Mode mode;
    int&& rvalue;
    void* opaque;
    int (*callback)(int);
    int Point::*member;
};

int g_target = 7;
Point g_point;
Derived g_derived;
Flags g_flags;
Mixed g_mixed;
Mode g_mode;
int g_grid[2][3];
Holder g_holder{Mode::On, static_cast<int&&>(g_target), nullptr, nullptr, &Point::y};
std::vector<int> g_vector;
std::vector<Point> g_points;
std::unique_ptr<int> g_unique;
std::shared_ptr<int> g_shared;
std::optional<int> g_optional;
std::map<int, int> g_map;
std::unordered_map<int, int> g_hash;
std::string g_string;

int main()
{
    return g_point.x;
}
