#include "check.h"
#include <memory>

struct Node
{
    static int alive;
    int v;
    explicit Node(int x) : v(x) { alive++; }
    ~Node() { alive--; }
};
int Node::alive = 0;

struct Shared : std::enable_shared_from_this<Shared>
{
};

TEST_MAIN("memory_smart")
{
    {
        auto u = std::make_unique<Node>(1);
        auto s = std::make_shared<Node>(2);
        auto s2 = s;
        CHECK(s.use_count() == 2 && Node::alive == 2);
        std::weak_ptr<Node> w = s;
        CHECK(!w.expired() && w.lock()->v == 2);
        s.reset();
        s2.reset();
        CHECK(w.expired());
        auto arr = std::make_unique<int[]>(4);
        arr[3] = 5;
        CHECK(arr[3] == 5);
        auto sh = std::make_shared<Shared>();
        CHECK(sh->shared_from_this() == sh);
        std::unique_ptr<Node, void (*)(Node *)> custom(new Node(3), [](Node *n) { delete n; });
    }
    CHECK(Node::alive == 0);
    alignas(Node) unsigned char buf[sizeof(Node)];
    Node *n = new (buf) Node(9);
    std::destroy_at(n);
}
