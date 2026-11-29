#include "user/desktop/wire/descriptor_slot.h"

namespace FeatherOS::Desktop::Wire
{

DescriptorSlot::DescriptorSlot(CloseFunction close, void* context)
    : m_close(close), m_context(context), m_descriptor(-1)
{
}

DescriptorSlot::~DescriptorSlot()
{
    Discard();
}

bool DescriptorSlot::Arrived(int descriptor, bool decoder_is_empty)
{
    if (descriptor < 0)
    {
        return false;
    }
    if (m_descriptor >= 0 || !decoder_is_empty)
    {
        m_close(m_context, descriptor);
        return false;
    }
    m_descriptor = descriptor;
    return true;
}

bool DescriptorSlot::Holds() const
{
    return m_descriptor >= 0;
}

int DescriptorSlot::Take()
{
    const int descriptor = m_descriptor;
    m_descriptor = -1;
    return descriptor;
}

void DescriptorSlot::Discard()
{
    if (m_descriptor >= 0)
    {
        m_close(m_context, m_descriptor);
        m_descriptor = -1;
    }
}

} // namespace FeatherOS::Desktop::Wire
