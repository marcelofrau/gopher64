#include "../probe_helpers.h"
#include <cassert>
#include <cstdio>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main() {
    // json_escape
    assert(g64probe::json_escape("plain") == "plain");
    assert(g64probe::json_escape("a\"b\\c\nd\re\tf") == "a\\\"b\\\\c\\nd\\re\\tf");
    assert(g64probe::json_escape(std::string("hi\x01\x1f!", 5)) == "hi!");

    // query_param
    assert(g64probe::query_param("a=1&b=hello&c=", "a") == "1");
    assert(g64probe::query_param("a=1&b=hello&c=", "b") == "hello");
    assert(g64probe::query_param("a=1&b=hello&c=", "c").empty());
    assert(g64probe::query_param("a=1&b=hello", "missing").empty());
    assert(g64probe::query_param("aa=1&a=2", "a") == "2");
    assert(g64probe::query_param("a=1", "").empty());

    // parse_vi_disable
    assert(g64probe::parse_vi_disable("") == -2);
    assert(g64probe::parse_vi_disable("none") == 0);
    assert(g64probe::parse_vi_disable("0") == 0);
    assert(g64probe::parse_vi_disable("all") == 0x3f);
    assert(g64probe::parse_vi_disable("0x15") == 0x15);
    assert(g64probe::parse_vi_disable("255") == 0x3f);
    assert(g64probe::parse_vi_disable("aa") == (1 << 0));
    assert(g64probe::parse_vi_disable("scale,dither,gamma") == ((1 << 1) | (1 << 3) | (1 << 5)));
    assert(g64probe::parse_vi_disable("serrate,divot") == ((1 << 2) | (1 << 4)));
    assert(g64probe::parse_vi_disable("unknown") == 0);

    // is_control_authorized
    assert(g64probe::is_control_authorized("POST", "POST /exit HTTP/1.1\r\nX-G64-Control: 1\r\n\r\n"));
    assert(g64probe::is_control_authorized("POST", "POST /exit HTTP/1.1\r\nx-g64-control: 1\r\n\r\n"));
    assert(!g64probe::is_control_authorized("GET", "GET /exit HTTP/1.1\r\nX-G64-Control: 1\r\n\r\n"));
    assert(!g64probe::is_control_authorized("POST", "POST /exit HTTP/1.1\r\nHost: xbox\r\n\r\n"));
    assert(!g64probe::is_control_authorized("POST", "POST /exit HTTP/1.1\r\nX-G64-Control: 0\r\n\r\n"));

    // split_target
    std::string path, query;
    g64probe::split_target("/mode?blit=1&osd=0", path, query);
    assert(path == "/mode" && query == "blit=1&osd=0");
    g64probe::split_target("/status", path, query);
    assert(path == "/status" && query.empty());

    // tail_lines
    assert(g64probe::tail_lines("l1\nl2\nl3\nl4\n", 2) == "l3\nl4\n");
    assert(g64probe::tail_lines("l1\nl2\nl3", 2) == "l2\nl3");
    assert(g64probe::tail_lines("single", 5) == "single");
    assert(g64probe::tail_lines("a\nb\nc\n", 0) == "c\n");
    assert(g64probe::tail_lines("", 10).empty());

    std::puts("PASS: probe_helpers");
    return 0;
}
