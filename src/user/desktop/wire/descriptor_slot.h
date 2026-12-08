#ifndef FEATHEROS_USER_DESKTOP_WIRE_DESCRIPTOR_SLOT_H
#define FEATHEROS_USER_DESKTOP_WIRE_DESCRIPTOR_SLOT_H

namespace FeatherOS::Desktop::Wire
{

// Closing is injected so the slot includes no system header: the compositor passes a function
// that calls close.
using CloseFunction = void (*)(void* context, int descriptor);

// At most one received descriptor, which belongs to the message at the first byte of the read it
// arrived with (D5). Every descriptor handed to Arrived is, exactly once, either returned by Take
// (the caller then owns it) or closed: at once when refused, by Discard, or by the destructor.
class DescriptorSlot
{
public:
    DescriptorSlot(CloseFunction close, void* context);
    ~DescriptorSlot();
    DescriptorSlot(const DescriptorSlot&) = delete;
    DescriptorSlot& operator=(const DescriptorSlot&) = delete;

    // False, with the descriptor closed, for a second descriptor or one arriving while the decoder
    // holds a partial message; the client is then a protocol error. A negative descriptor is
    // invalid and refused without a close.
    bool Arrived(int descriptor, bool decoder_is_empty);

    bool Holds() const;

    // The held descriptor, now the caller's, or -1.
    int Take();

    void Discard();

private:
    CloseFunction m_close;
    void* m_context;
    int m_descriptor;
};

} // namespace FeatherOS::Desktop::Wire

#endif
