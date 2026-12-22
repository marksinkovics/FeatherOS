#include <stdio.h>

#include <string>
#include <vector>

int main(int argc, char** argv)
{
    std::vector<std::string> words;
    for (int index = 1; index < argc; ++index)
    {
        words.emplace_back(argv[index]);
    }
    std::string joined;
    for (const std::string& word : words)
    {
        joined += word + ' ';
    }
    printf("sdk-cxx %zu args: %s\n", words.size(), joined.c_str());
    return 0;
}
