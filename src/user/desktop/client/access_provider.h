#ifndef FEATHEROS_USER_DESKTOP_CLIENT_ACCESS_PROVIDER_H
#define FEATHEROS_USER_DESKTOP_CLIENT_ACCESS_PROVIDER_H

#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::Desktop
{

class Connection;

// The toolkit's numbers (window_access.cpp ties them to its enums): the Protected state bit and
// the Reset event.
constexpr uint32_t AccessStateProtected = 1U << 15;
constexpr uint32_t AccessEventReset = 7;

// A node of the program's own model: (0, 0) is the root, whose children are the window's top
// nodes (design ui-text-accessibility.md 2.3, 2.4).
struct AccessRef
{
    uint32_t widget = 0;
    uint32_t sub = 0;

    bool operator==(const AccessRef& other) const
    {
        return widget == other.widget && sub == other.sub;
    }
};

// What OnNode fills. The strings are views the provider keeps valid until its next call; the
// provider need not clean them: AccessProvider cuts every string on a UTF-8 boundary, turns
// control characters into spaces, and empties the value of a Protected node.
struct AccessNodeData
{
    AccessRef parent;
    uint32_t role = 0;
    uint32_t states = 0;
    uint32_t actions = 0;
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t child_count = 0;
    // `set_index` is 0-based as on the wire, and 0 with no set.
    uint32_t set_size = 0;
    uint32_t set_index = 0;
    // A range has minimum below maximum; every other node leaves all four 0.
    int32_t value = 0;
    int32_t minimum = 0;
    int32_t maximum = 0;
    int32_t step = 0;
    // Bytes, but clusters for a Protected node, whose byte length would leak the secret's: a
    // provider that does not count clusters leaves `protected_in_clusters` false and a Protected
    // node then sends no length and no caret.
    bool protected_in_clusters = false;
    uint32_t text_length = 0;
    uint32_t caret = Wire::AccessNone;
    uint32_t anchor = Wire::AccessNone;
    uint32_t relation = 0;
    AccessRef relation_node;
    std::string_view name;
    std::string_view text;
    std::string_view description;
    std::string_view shortcut;
    std::string_view identifier;
};

// A program's answers to a reader's queries and actions, and its events (design 2.4). The program
// implements the On functions over its own model and gives each relayed query to Answer, each
// action to Perform (Listener::OnAccessQuery and OnAccessAction); everything the reader's message
// or the model can get wrong ends here: ids that name nothing, a flood, a huge range, lengths,
// rectangles, strings. The compositor checks the reply again and does not read its meaning.
class AccessProvider
{
public:
    // Queries and actions one provider answers in a window of `BudgetWindowMs`; past it the
    // answer is Busy.
    static constexpr uint32_t BudgetWindowMs = 100;
    static constexpr uint32_t BudgetQueries = 512;
    // Events sent in one `EventWindowMs`, then one Reset and nothing until the next window.
    static constexpr uint32_t EventWindowMs = 20;
    static constexpr uint32_t EventsPerWindow = 32;
    // The compositor passes 4 announcements a second.
    static constexpr uint32_t AnnouncementsPerSecond = 4;
    // Coordinates are kept inside this, so that no sum overflows.
    static constexpr int32_t MaxCoordinate = 1 << 24;

    AccessProvider() = default;
    virtual ~AccessProvider();
    AccessProvider(const AccessProvider&) = delete;
    AccessProvider& operator=(const AccessProvider&) = delete;

    // The reply, as the wire's kind of reply for `query`; false only when the connection cannot
    // take it. Replies Busy past the budget.
    bool Answer(Connection& connection, uint32_t surface, const Wire::AccessQuery& query,
                int64_t now_ms);
    // AccessDone: Ok when the action ran, Refused for an action that is not one bit of the wire's
    // set or that the model refuses.
    bool Perform(Connection& connection, uint32_t surface, const Wire::AccessAction& action,
                 int64_t now_ms);

    // The server's AccessState flags: Wire::AccessQueriesMayCome, Wire::AccessSendFocusEvents.
    void SetFlags(uint32_t flags);
    uint32_t Flags() const;
    bool SendsEvents() const;

    // The event of `surface`, with its rectangle kept inside the limits; dropped without a reader
    // asking (no AccessSendFocusEvents). Past EventsPerWindow in a window one Reset is sent.
    bool Event(Connection& connection, uint32_t surface, Wire::AccessEvent event, int64_t now_ms);
    // Sent as a request of `surface`, a surface of this program (the compositor passes it only for
    // the one with the keyboard). Dropped past AnnouncementsPerSecond; the text is cut on a
    // boundary and cleaned.
    bool Announce(Connection& connection, uint32_t surface, std::string_view text, bool urgent,
                  int64_t now_ms);

    // The largest prefix of `text` of at most `limit` bytes that ends on a character boundary, and
    // the text cleaned the way every string of a reply is: bytes that are not UTF-8 become '?',
    // control characters spaces, a tab and a newline too unless `keep_layout` (a value, an action's
    // text). The length is kept; `limit` applies to the result.
    static std::string CleanText(std::string_view text, size_t limit, bool keep_layout = false);

protected:
    // Each returns a status of the wire (Wire::AccessOk ...).
    virtual uint32_t OnNode(uint32_t surface, AccessRef ref, AccessNodeData* data) = 0;
    // From `first`, at most `capacity` (64) of them; `total` is all.
    virtual uint32_t OnChildren(uint32_t surface, AccessRef ref, uint32_t first, AccessRef* out,
                                uint32_t capacity, uint32_t* count, uint32_t* total) = 0;
    // The deepest node at the point in the surface's pixels.
    virtual uint32_t OnNodeAt(uint32_t surface, int32_t x, int32_t y, AccessRef* ref);
    // The rectangles of text (kind Wire::QueryRectangles, `a` to `b`) or the range of the unit
    // `a` around `b` (Wire::QueryUnitRange). Refused unless overridden.
    virtual uint32_t OnRange(uint32_t surface, AccessRef ref, uint32_t kind, uint32_t a, uint32_t b,
                             Wire::AccessRange* range);
    // `action` is one bit of the wire's actions.
    virtual uint32_t OnAction(uint32_t surface, AccessRef ref, uint32_t action, int32_t value,
                              std::string_view text) = 0;
    virtual void OnFlags(uint32_t flags);

private:
    bool Admit(int64_t now_ms);
    bool AnswerNode(Connection& connection, uint32_t surface, uint32_t serial, AccessRef ref);
    bool AnswerString(Connection& connection, uint32_t surface, const Wire::AccessQuery& query);
    bool AnswerChildren(Connection& connection, uint32_t surface, const Wire::AccessQuery& query);
    bool AnswerRange(Connection& connection, uint32_t surface, const Wire::AccessQuery& query);
    bool Refuse(Connection& connection, uint32_t surface, const Wire::AccessQuery& query,
                uint32_t status);

    uint32_t m_flags = 0;
    int64_t m_budget_start = 0;
    uint32_t m_budget_used = 0;
    int64_t m_event_start = 0;
    uint32_t m_events = 0;
    bool m_reset_sent = false;
    int64_t m_announce_start = 0;
    uint32_t m_announced = 0;
};

} // namespace FeatherOS::Desktop

#endif
