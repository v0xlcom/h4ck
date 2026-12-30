// Drives others.h by hand: reads "quiet", "release" and "end" from stdin. others_test.py starts it with players of its own.
#include "others.h"

#include <iostream>

int main(int argc, char** argv)
{
    h4ck::Others others;
    others.only = argc > 1 ? argv[1] : "h4ck test"; // Never the programs of the user.
    others.begin();
    std::string line;
    while (std::getline(std::cin, line) && line != "end")
    {
        line == "quiet" ? others.quiet() : others.release();
    }
    others.end();
}
