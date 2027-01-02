// Fixture for the value formatter tests: one global of each type, laid out by our libcxx.
#include <array>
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

struct Node
{
    int value;
    Node* next;
};
struct Named
{
    std::string name;
    std::vector<int> items;
    Point where;
    Node* head;
};
struct Shape
{
    virtual ~Shape() {}
    virtual int Sides() const { return 0; }
    int id = 0;
};
struct Square : Shape
{
    int side = 4;
};
struct VBase
{
    int v = 1;
};
struct VLeft : virtual VBase
{
    int left = 2;
};
struct VRight : virtual VBase
{
    int right = 3;
};
struct Diamond : VLeft, VRight
{
    int top = 4;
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
Node g_tail{2, nullptr};
Node g_head{1, &g_tail};
Node* g_node = &g_head;
Point& g_point_ref = g_point;
const Point& g_const_ref = g_point;
Named g_named;
Named* g_named_ptr = &g_named;
Square g_square;
Shape* g_shape = &g_square;
Diamond g_diamond;
std::array<int, 3> g_array;
std::pair<int, std::string> g_pair;
std::vector<std::string> g_strings;
std::vector<Named> g_nameds;
std::map<std::string, Point> g_named_map;
char g_chars[8] = "hello";
const char* g_cstr = "world";
std::unique_ptr<Node> g_unique_node;

int main()
{
    return g_point.x;
}
