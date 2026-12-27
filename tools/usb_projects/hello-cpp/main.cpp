#include <iostream>
#include <string>
#include <vector>
static int Square(int v) { return v * v; }
int main()
{
    std::vector<std::string> words = {"hello", "from", "FeatherOS", "C++"};
    std::string line;
    for (const std::string &word : words)
    {
        if (!line.empty())
            line += ' ';
        line += word;
    }
    std::cout << line << std::endl;
    int sum = 0;
    for (int i = 1; i <= 10; i++)
        sum += Square(i);
    std::cout << "sum of squares 1..10 = " << sum << std::endl;
    return 0;
}
