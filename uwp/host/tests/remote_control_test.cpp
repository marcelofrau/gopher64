#include "../remote_control.cpp"
#include <cassert>
#include <cstdio>
#include <thread>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main() {
    std::vector<RemoteInputStep> steps;
    std::string error;
    assert(remote_parse_input("start:100,none:500,A+cu+x-80+y70:200", steps, error) && steps.size() == 3);
    assert(steps[0].keys == 1u << 4 && steps[0].ms == 100 && steps[1].keys == 0);
    assert(steps[2].keys == ((1u << 7) | (1u << 11) | (0xB0u << 16) | (70u << 24)));
    for (const char* bad : {"", "a", "a:", "a:0", "a:-5", "a:10001", "q:100", "x99:100", "x:100", "a+:100", "a:5x",
                            ":100", "a:100,", "a:10000,a:10000,a:10000,a:10000,a:10000,a:10000,a:1"}) {
        assert(!remote_parse_input(bad, steps, error) && steps.empty());
    }
    std::string many = "a:1";
    for (int i = 0; i < 64; ++i) many += ",a:1";
    assert(!remote_parse_input(many, steps, error));

    assert(remote_url_decode("Perfect%20Dark%2B%zz%") == "Perfect Dark+%zz%");

    remote_set_games({{"Mario Kart 64", "k"}, {"Mario Party", "p"}, {"Mario", "m"}, {"1080 Snow", "s"}});
    RemoteGame game;
    assert(remote_find_game("kart", game, error) && game.path == "k");
    assert(remote_find_game("MARIO", game, error) && game.path == "m");
    assert(remote_find_game("1", game, error) && game.path == "p");
    assert(remote_find_game("1080", game, error) && game.path == "s");
    assert(!remote_find_game("mario ", game, error) && !remote_find_game("zelda", game, error));
    assert(!remote_find_game("", game, error));

    remote_set_phase("game", "A \"B\"");
    assert(remote_in_game() && remote_state_json().find("A \\\"B\\\"") != std::string::npos);
    assert(g64_uwp_remote_input(0x80) == 0x80);
    remote_queue_input({{(1u << 4) | (70u << 24), 30}, {1u << 7, 30}});
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // not started until the game reads it
    assert(g64_uwp_remote_input(0) == ((1u << 4) | (70u << 24)));
    assert(g64_uwp_remote_input(5u << 16) == ((1u << 4) | (5u << 16)));
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    assert(g64_uwp_remote_input(0) == 1u << 7);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    assert(g64_uwp_remote_input(0) == 0);
    remote_queue_input({{1, 1000}});
    remote_set_phase("menu");
    assert(g64_uwp_remote_input(0) == 0 && !remote_in_game());

    remote_post_command({RemoteCommand::Kind::Launch, "k"});
    assert(remote_take_command().path == "k" && remote_take_command().kind == RemoteCommand::Kind::None);
    std::puts("PASS: remote control");
}
