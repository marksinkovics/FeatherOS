#ifndef FEATHEROS_TESTS_FAKE_FW_CFG_H
#define FEATHEROS_TESTS_FAKE_FW_CFG_H

#include "kernel/firmware/fw_cfg.h"
#include "kernel/support/physical_memory.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::Testing
{

// A fw_cfg device behind the port. It decodes keys, the directory and the DMA descriptor byte by
// byte, and fails the running test on an access a real device would fault on.
class FakeFwCfg final : public Firmware::FwCfgPort
{
public:
    struct File
    {
        std::string name;
        uint16_t selector;
        std::vector<uint8_t> content;
        // The size the directory announces, when it is not content.size().
        std::optional<uint32_t> announced_size = std::nullopt;
    };

    enum class DmaMode : uint8_t
    {
        Complete,
        Error,
        Hang,
    };

    struct DmaRecord
    {
        uint64_t descriptor_physical;
        uint8_t descriptor[16];
        uint32_t control;
        uint32_t length;
        uint64_t address;
        std::vector<uint8_t> payload;
    };

    explicit FakeFwCfg(PhysicalMemory& memory);

    void Select(uint16_t key) override;
    uint8_t ReadByte() override;
    void StartDma(uint64_t descriptor_physical) override;

    // The device's configuration.
    std::string signature = "QEMU";
    uint32_t features = 3;
    std::vector<File> files;
    // The count the directory announces, when it is not files.size().
    std::optional<uint32_t> directory_count;
    DmaMode dma_mode = DmaMode::Complete;
    // Runs at StartDma, once the descriptor and payload are decoded and before they are applied.
    std::function<void(const DmaRecord&)> on_dma;

    // What happened.
    uint64_t data_reads = 0;
    std::vector<DmaRecord> dma;

private:
    std::vector<uint8_t> Item(uint16_t key) const;

    PhysicalMemory& memory_;
    std::vector<uint8_t> current_;
    size_t position_ = 0;
    uint16_t current_key_ = 0;
    size_t feature_bytes_read_ = 0;
    bool features_seen_ = false;
};

} // namespace FeatherOS::Testing

#endif
