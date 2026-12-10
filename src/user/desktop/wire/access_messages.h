#ifndef FEATHEROS_USER_DESKTOP_WIRE_ACCESS_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_ACCESS_MESSAGES_H

// The bodies of the accessibility protocol, Y2 (ui-text-accessibility.md 2.3, design 1.15).
// Included by messages.h after Opcode and the constants it uses, and by nothing else.
//
// A reader's query, action or highlight is a request; the server relays a query and an action to
// the app as events of the surface, and an app's reply as a request of the surface, which the
// server relays to the reader as the Relay events. One body per message, two opcodes (D13). The
// requests that only a reader may send need the Assistive role; an app's replies need none.

namespace FeatherOS::Desktop::Wire
{

constexpr uint32_t AccessTextLength = 256;
constexpr uint32_t MaxAccessChildren = 64;
constexpr uint32_t MaxAccessRectangles = 8;
// One reader; the second comes with zoom and the narrator together (M42 1.15).
constexpr uint32_t MaxAccessReaders = 1;

// Window 0's node numbers (widget); the sub is the surface, except for the desktop's 0. The desktop
// holds the windows and layers, a window its decoration's buttons and its client's content, and a
// popup hangs under its parent.
constexpr uint32_t AccessZeroDesktop = 1;
constexpr uint32_t AccessZeroWindow = 2;
constexpr uint32_t AccessZeroClose = 3;
constexpr uint32_t AccessZeroMinimize = 4;
constexpr uint32_t AccessZeroMaximize = 5;
constexpr uint32_t AccessZeroContent = 6;
constexpr uint32_t AccessZeroLayer = 7;
constexpr uint32_t AccessZeroPopup = 8;

// AccessAttach::flags
constexpr uint32_t AccessAttachTree = 1;
constexpr uint32_t AccessAttachHighlight = 2;
constexpr uint32_t AccessAttachKeys = 4; // refused by ValidAccessAttach until Y6
// AccessState::flags
constexpr uint32_t AccessQueriesMayCome = 1;
constexpr uint32_t AccessSendFocusEvents = 2;

// The status of a reply.
constexpr uint32_t AccessOk = 0;
constexpr uint32_t AccessNoSuchNode = 1;
constexpr uint32_t AccessRefused = 2;
constexpr uint32_t AccessTimeout = 3;
constexpr uint32_t AccessGone = 4;
constexpr uint32_t AccessBusy = 5;

// AccessQuery::kind
constexpr uint32_t QueryNode = 1;
constexpr uint32_t QueryChildren = 2;
constexpr uint32_t QueryString = 3;
constexpr uint32_t QueryRectangles = 4;
constexpr uint32_t QueryNodeAtPoint = 5;
constexpr uint32_t QueryUnitRange = 6;

// AccessString::kind
constexpr uint32_t StringName = 1;
constexpr uint32_t StringValue = 2;
constexpr uint32_t StringDescription = 3;
constexpr uint32_t StringShortcut = 4;

// The widget's own limit for a value or a text.
constexpr uint32_t MaxAccessTextBytes = 256U * 1024;
// A point in a query, in screen pixels (the screen is at most 16384 a side).
constexpr uint32_t MaxAccessPoint = 16384;
// AccessQuery::a of kind QueryUnitRange: cluster, word, line, in that order (Y1 fixes the names).
constexpr uint32_t AccessUnitCount = 3;
// AccessAnnounce::urgency: polite, urgent.
constexpr uint32_t AnnounceUrgent = 1;

// The toolkit's numbers (server_access.cpp ties them to its enums): the last role, the bits of
// states and of actions, the last relation.
constexpr uint32_t MaxAccessRole = 38;
constexpr uint32_t AccessStateBits = (1U << 21) - 1;
constexpr uint32_t AccessActionBits = (1U << 13) - 1;
constexpr uint32_t MaxAccessRelation = 4;

// A caret or anchor that is not set.
constexpr uint32_t AccessNone = 0xFFFFFFFF;

struct AccessAttach // object 0
{
    static constexpr Opcode Op = Opcode::AccessAttach;
    uint32_t flags;
};
static_assert(sizeof(AccessAttach) == 4 && offsetof(AccessAttach, flags) == 0);

// Window 0 is the compositor's own tree. Reader to server: object 0; server to app: object is the
// surface, and serial is the server's.
struct AccessQuery
{
    static constexpr Opcode Op = Opcode::AccessQuery;
    static constexpr Opcode EventOp = Opcode::RelayAccessQuery;
    uint32_t serial;
    uint32_t window;
    uint32_t widget;
    uint32_t sub;
    uint32_t kind;
    uint32_t a;
    uint32_t b;
    uint32_t c;
};
static_assert(sizeof(AccessQuery) == 32 && offsetof(AccessQuery, serial) == 0 &&
              offsetof(AccessQuery, window) == 4 && offsetof(AccessQuery, widget) == 8 &&
              offsetof(AccessQuery, sub) == 12 && offsetof(AccessQuery, kind) == 16 &&
              offsetof(AccessQuery, a) == 20 && offsetof(AccessQuery, b) == 24 &&
              offsetof(AccessQuery, c) == 28);

struct AccessAction
{
    static constexpr Opcode Op = Opcode::AccessAction;
    static constexpr Opcode EventOp = Opcode::RelayAccessAction;
    uint32_t serial;
    uint32_t window;
    uint32_t widget;
    uint32_t sub;
    uint32_t action;
    uint32_t value;
    char text[AccessTextLength];
};
static_assert(sizeof(AccessAction) == 280 && offsetof(AccessAction, serial) == 0 &&
              offsetof(AccessAction, window) == 4 && offsetof(AccessAction, widget) == 8 &&
              offsetof(AccessAction, sub) == 12 && offsetof(AccessAction, action) == 16 &&
              offsetof(AccessAction, value) == 20 && offsetof(AccessAction, text) == 24);

struct AccessHighlight // object 0; width 0 clears
{
    static constexpr Opcode Op = Opcode::AccessHighlight;
    uint32_t window;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};
static_assert(sizeof(AccessHighlight) == 20 && offsetof(AccessHighlight, window) == 0 &&
              offsetof(AccessHighlight, x) == 4 && offsetof(AccessHighlight, y) == 8 &&
              offsetof(AccessHighlight, width) == 12 && offsetof(AccessHighlight, height) == 16);

// The replies below are requests of the app's surface and events to the reader (object 0).
struct AccessNode
{
    static constexpr Opcode Op = Opcode::AccessNode;
    static constexpr Opcode EventOp = Opcode::RelayAccessNode;
    uint32_t serial;
    uint32_t status;
    uint32_t widget;
    uint32_t sub;
    uint32_t parent_widget; // 0, 0 for a root
    uint32_t parent_sub;
    uint32_t role;
    uint32_t states;
    uint32_t actions;
    int32_t x; // surface pixels
    int32_t y;
    int32_t width;
    int32_t height;
    uint32_t child_count;
    uint32_t set_size;
    uint32_t set_index;
    int32_t value;
    int32_t minimum;
    int32_t maximum;
    int32_t step;
    uint32_t text_length; // bytes
    uint32_t caret;       // AccessNone for none
    uint32_t anchor;
    uint32_t relation;
    uint32_t relation_widget;
    uint32_t relation_sub;
    // The widget's Identifier: app-chosen and untrusted, empty for an item and when none is set.
    char identifier[AccessTextLength];
};
static_assert(sizeof(AccessNode) == 360 && offsetof(AccessNode, serial) == 0 &&
              offsetof(AccessNode, status) == 4 && offsetof(AccessNode, widget) == 8 &&
              offsetof(AccessNode, sub) == 12 && offsetof(AccessNode, parent_widget) == 16 &&
              offsetof(AccessNode, parent_sub) == 20 && offsetof(AccessNode, role) == 24 &&
              offsetof(AccessNode, states) == 28 && offsetof(AccessNode, actions) == 32 &&
              offsetof(AccessNode, x) == 36 && offsetof(AccessNode, y) == 40 &&
              offsetof(AccessNode, width) == 44 && offsetof(AccessNode, height) == 48 &&
              offsetof(AccessNode, child_count) == 52 && offsetof(AccessNode, set_size) == 56 &&
              offsetof(AccessNode, set_index) == 60 && offsetof(AccessNode, value) == 64 &&
              offsetof(AccessNode, minimum) == 68 && offsetof(AccessNode, maximum) == 72 &&
              offsetof(AccessNode, step) == 76 && offsetof(AccessNode, text_length) == 80 &&
              offsetof(AccessNode, caret) == 84 && offsetof(AccessNode, anchor) == 88 &&
              offsetof(AccessNode, relation) == 92 && offsetof(AccessNode, relation_widget) == 96 &&
              offsetof(AccessNode, relation_sub) == 100 && offsetof(AccessNode, identifier) == 104);

struct AccessChild
{
    uint32_t widget;
    uint32_t sub;
};
static_assert(sizeof(AccessChild) == 8);

struct AccessChildren
{
    static constexpr Opcode Op = Opcode::AccessChildren;
    static constexpr Opcode EventOp = Opcode::RelayAccessChildren;
    uint32_t serial;
    uint32_t status;
    uint32_t first;
    uint32_t count; // of entries used, at most MaxAccessChildren
    uint32_t total;
    AccessChild children[MaxAccessChildren];
};
static_assert(sizeof(AccessChildren) == 532 && offsetof(AccessChildren, serial) == 0 &&
              offsetof(AccessChildren, status) == 4 && offsetof(AccessChildren, first) == 8 &&
              offsetof(AccessChildren, count) == 12 && offsetof(AccessChildren, total) == 16 &&
              offsetof(AccessChildren, children) == 20);

struct AccessString
{
    static constexpr Opcode Op = Opcode::AccessString;
    static constexpr Opcode EventOp = Opcode::RelayAccessString;
    uint32_t serial;
    uint32_t status;
    uint32_t kind; // StringName ... StringShortcut
    uint32_t offset;
    uint32_t total;
    char text[AccessTextLength];
};
static_assert(sizeof(AccessString) == 276 && offsetof(AccessString, serial) == 0 &&
              offsetof(AccessString, status) == 4 && offsetof(AccessString, kind) == 8 &&
              offsetof(AccessString, offset) == 12 && offsetof(AccessString, total) == 16 &&
              offsetof(AccessString, text) == 20);

struct AccessRectangle
{
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};
static_assert(sizeof(AccessRectangle) == 16);

struct AccessRange
{
    static constexpr Opcode Op = Opcode::AccessRange;
    static constexpr Opcode EventOp = Opcode::RelayAccessRange;
    uint32_t serial;
    uint32_t status;
    uint32_t begin;
    uint32_t end;
    uint32_t count; // of rectangles used, at most MaxAccessRectangles
    AccessRectangle rectangles[MaxAccessRectangles];
};
static_assert(sizeof(AccessRange) == 148 && offsetof(AccessRange, serial) == 0 &&
              offsetof(AccessRange, status) == 4 && offsetof(AccessRange, begin) == 8 &&
              offsetof(AccessRange, end) == 12 && offsetof(AccessRange, count) == 16 &&
              offsetof(AccessRange, rectangles) == 20);

struct AccessDone
{
    static constexpr Opcode Op = Opcode::AccessDone;
    static constexpr Opcode EventOp = Opcode::RelayAccessDone;
    uint32_t serial;
    uint32_t status;
};
static_assert(sizeof(AccessDone) == 8 && offsetof(AccessDone, serial) == 0 &&
              offsetof(AccessDone, status) == 4);

struct AccessEvent
{
    static constexpr Opcode Op = Opcode::AccessEvent;
    static constexpr Opcode EventOp = Opcode::RelayAccessEvent;
    uint32_t window;
    uint32_t widget;
    uint32_t sub;
    uint32_t kind;
    uint32_t a;
    uint32_t b;
    uint32_t c;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};
static_assert(sizeof(AccessEvent) == 44 && offsetof(AccessEvent, window) == 0 &&
              offsetof(AccessEvent, widget) == 4 && offsetof(AccessEvent, sub) == 8 &&
              offsetof(AccessEvent, kind) == 12 && offsetof(AccessEvent, a) == 16 &&
              offsetof(AccessEvent, b) == 20 && offsetof(AccessEvent, c) == 24 &&
              offsetof(AccessEvent, x) == 28 && offsetof(AccessEvent, y) == 32 &&
              offsetof(AccessEvent, width) == 36 && offsetof(AccessEvent, height) == 40);

struct AccessAnnounce
{
    static constexpr Opcode Op = Opcode::AccessAnnounce;
    static constexpr Opcode EventOp = Opcode::RelayAccessAnnounce;
    uint32_t window;
    uint32_t urgency;
    char text[AccessTextLength];
};
static_assert(sizeof(AccessAnnounce) == 264 && offsetof(AccessAnnounce, window) == 0 &&
              offsetof(AccessAnnounce, urgency) == 4 && offsetof(AccessAnnounce, text) == 8);

struct AccessState // event, object 0
{
    static constexpr Opcode Op = Opcode::AccessState;
    uint32_t flags; // AccessQueriesMayCome, AccessSendFocusEvents
};
static_assert(sizeof(AccessState) == 4 && offsetof(AccessState, flags) == 0);

struct AccessKey // event, object 0
{
    static constexpr Opcode Op = Opcode::AccessKey;
    uint32_t code;
    uint32_t kind; // KeyRelease, KeyPress or KeyRepeat
    uint32_t modifiers;
};
static_assert(sizeof(AccessKey) == 12 && offsetof(AccessKey, code) == 0 &&
              offsetof(AccessKey, kind) == 4 && offsetof(AccessKey, modifiers) == 8);

// Roles, states and actions are the toolkit's numbers (Y1): the checks read no meaning. A reply
// that is not Ok carries nothing but its serial and status.
bool ValidAccessStatus(uint32_t status);
bool ValidAccessAttach(const AccessAttach& attach);
bool ValidAccessState(const AccessState& state);
bool ValidAccessQuery(const AccessQuery& query);
bool ValidAccessNode(const AccessNode& node);
bool ValidAccessChildren(const AccessChildren& children);
bool ValidAccessString(const AccessString& string);
bool ValidAccessRange(const AccessRange& range);
bool ValidAccessDone(const AccessDone& done);
bool ValidAccessAction(const AccessAction& action);
bool ValidAccessHighlight(const AccessHighlight& highlight);
bool ValidAccessEvent(const AccessEvent& event);
bool ValidAccessAnnounce(const AccessAnnounce& announce);

} // namespace FeatherOS::Desktop::Wire

#endif
