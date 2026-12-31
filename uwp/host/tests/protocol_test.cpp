#include "../protocol.cpp"
#include <cassert>
#include <cstdio>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main() {
    // LaunchPass / RetroPass standard format
    assert(parse_protocol_cmd(R"(gopher64.exe "E:\Games\N64\Super Mario 64 (USA).z64")") ==
           R"(E:\Games\N64\Super Mario 64 (USA).z64)");
    assert(parse_protocol_cmd(R"(Gopher64-UWP.EXE "D:\ROMs\Nintendo 64\Zelda - Ocarina of Time.z64")") ==
           R"(D:\ROMs\Nintendo 64\Zelda - Ocarina of Time.z64)");
    assert(parse_protocol_cmd(R"(gopher64 "E:\N64\Mario Kart 64.zip")") ==
           R"(E:\N64\Mario Kart 64.zip)");

    // With desktop flags (e.g. ES-DE style)
    assert(parse_protocol_cmd(R"(gopher64.exe --fullscreen "E:\N64\GoldenEye 007.z64")") ==
           R"(E:\N64\GoldenEye 007.z64)");
    assert(parse_protocol_cmd(R"(gopher64.exe -f --widescreen --overclock true "E:\N64\Perfect Dark.z64")") ==
           R"(E:\N64\Perfect Dark.z64)");
    assert(parse_protocol_cmd(R"(gopher64.exe -e "E:\N64\Banjo-Kazooie.z64")") ==
           R"(E:\N64\Banjo-Kazooie.z64)");
    assert(parse_protocol_cmd(R"(gopher64.exe --exec=E:\N64\StarFox.z64)") ==
           R"(E:\N64\StarFox.z64)");
    assert(parse_protocol_cmd(R"(gopher64.exe "--exec=E:\N64\Star Fox 64.z64")") ==
           R"(E:\N64\Star Fox 64.z64)");

    // Direct path without executable name, quoted and unquoted with spaces
    assert(parse_protocol_cmd(R"("E:\Games\N64\F-Zero X.z64")") == R"(E:\Games\N64\F-Zero X.z64)");
    assert(parse_protocol_cmd(R"(E:\Games\N64\Mario.z64)") == R"(E:\Games\N64\Mario.z64)");
    assert(parse_protocol_cmd(R"(gopher64.exe E:\Games\N64\Super Mario 64.z64)") ==
           R"(E:\Games\N64\Super Mario 64.z64)");

    // Unicode UTF-8 filenames
    assert(parse_protocol_cmd("gopher64.exe \"E:\\N64\\Pok\xC3\xA9mon Stadium.z64\"") ==
           "E:\\N64\\Pok\xC3\xA9mon Stadium.z64");

    // Empty / invalid inputs
    assert(parse_protocol_cmd("").empty());
    assert(parse_protocol_cmd("   ").empty());
    assert(parse_protocol_cmd("gopher64.exe").empty());
    assert(parse_protocol_cmd("gopher64.exe --fullscreen").empty());
    assert(parse_protocol_cmd(std::string_view("gopher64.exe \"E:\\a\0b.z64\"", 24)).empty());

    // launchOnExit validation
    assert(is_valid_launch_on_exit("LaunchPass:"));
    assert(is_valid_launch_on_exit("retropass:"));
    assert(is_valid_launch_on_exit("es-de://return"));
    assert(!is_valid_launch_on_exit(""));
    assert(!is_valid_launch_on_exit("LaunchPass"));
    assert(!is_valid_launch_on_exit(":foo"));
    assert(!is_valid_launch_on_exit("1bad:"));
    assert(!is_valid_launch_on_exit("bad uri:"));

    std::puts("PASS: protocol");
    return 0;
}
