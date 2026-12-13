#include "user/desktop/session/control_reader.h"

namespace FeatherOS::Desktop::Session
{

ControlReader::ControlReader() : m_decoder(ControlDirection::ToCompositor) {}

DrainResult ControlReader::Drain(ControlSource& source, ControlSink& sink, size_t limit)
{
    size_t total = 0;
    while (total < limit)
    {
        uint8_t buffer[256];
        const int64_t count = source.Read(buffer, sizeof(buffer));
        if (count == 0)
        {
            return DrainResult::Idle;
        }
        if (count < 0)
        {
            return DrainResult::Lost;
        }
        total += static_cast<size_t>(count);
        size_t offset = 0;
        while (offset < static_cast<size_t>(count))
        {
            offset += m_decoder.Feed(buffer + offset, static_cast<size_t>(count) - offset);
            for (;;)
            {
                ControlMessage message;
                const Wire::DecodeStatus status = m_decoder.Next(&message);
                if (status == Wire::DecodeStatus::Need)
                {
                    break;
                }
                if (status == Wire::DecodeStatus::Bad)
                {
                    return DrainResult::Bad;
                }
                switch (message.op)
                {
                case ControlOp::Grant:
                    sink.OnGrant(message.body.grant);
                    break;
                case ControlOp::Revoke:
                    sink.OnRevoke(ProcessOf(message.body.revoke.process_low,
                                            message.body.revoke.process_high));
                    break;
                case ControlOp::AppEnded:
                    sink.OnAppEnded(
                        ProcessOf(message.body.ended.process_low, message.body.ended.process_high),
                        message.body.ended.status);
                    break;
                case ControlOp::EndClients:
                    sink.OnEndClients();
                    break;
                case ControlOp::Quit:
                    sink.OnQuit();
                    break;
                case ControlOp::SetSession:
                    sink.OnSetSession(message.body.session);
                    break;
                case ControlOp::EndCancelled:
                    sink.OnEndCancelled(ProcessOf(message.body.refusal.process_low,
                                                  message.body.refusal.process_high));
                    break;
                case ControlOp::Deliver:
                    sink.OnDeliver(message.body.deliver);
                    break;
                case ControlOp::Ping:
                    sink.OnPing(message.body.ping.serial);
                    break;
                default:
                    break;
                }
            }
        }
    }
    return DrainResult::Idle;
}

} // namespace FeatherOS::Desktop::Session
