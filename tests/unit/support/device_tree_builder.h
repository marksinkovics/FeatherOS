#ifndef FEATHEROS_TESTS_SUPPORT_DEVICE_TREE_BUILDER_H
#define FEATHEROS_TESTS_SUPPORT_DEVICE_TREE_BUILDER_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace FeatherOS::Testing
{

// Builds a flattened device tree blob; properties of a node go before its children.
class TreeBuilder
{
public:
    void Begin(const char* name);
    void End();
    void Cells(const char* name, const std::vector<uint32_t>& cells);
    void Flag(const char* name);
    void String(const char* name, const char* value);
    void Bytes(const char* name, const std::vector<uint8_t>& bytes);
    // Ends the structure block and returns the blob.
    std::vector<uint8_t> Finish();

    // The blocks as Finish() left them, and a blob made of any pair of them with a consistent
    // header, for trees cut short or damaged. The last block ends the blob, so a read past it
    // leaves the allocation.
    const std::vector<uint8_t>& Structure() const;
    const std::string& Strings() const;
    static std::vector<uint8_t> Assemble(const std::vector<uint8_t>& structure,
                                         const std::string& strings, bool structure_last = false);

private:
    void Word(uint32_t value);
    void Text(const char* text);
    void Header(const char* name, uint32_t length);

    std::vector<uint8_t> structure_;
    std::string strings_;
    std::map<std::string, uint32_t> name_offsets_;
};

} // namespace FeatherOS::Testing

#endif
