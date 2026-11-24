#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    puts("CMake fixture");
    return argc > 1 && strcmp(argv[1], "two words") != 0;
}
