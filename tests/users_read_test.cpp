// users.cpp: users.txt is only written when it was read whole, or isn't there, and always whole (renamed into place).
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#include "users.h"

namespace fs = std::filesystem;
static std::string g_root;
namespace nx {
void log(const char*, ...) {}
namespace plat {
std::string data_root() { return g_root; }
}  // namespace plat
}  // namespace nx

static int g_bad = 0;
#define CHECK(x) \
    if (!(x)) std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x), g_bad++

static std::string read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}
static void put(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

// Each case in a new process: users.cpp reads the file once.
template <class F>
static void run(const char* name, F f) {
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        g_root = (fs::temp_directory_path() / ("nx_users_" + std::to_string(getpid()))).string();
        fs::remove_all(g_root);
        fs::create_directories(g_root);
        f(fs::path(g_root) / "users.txt");
        fs::remove_all(g_root);
        std::fflush(stdout);
        _exit(g_bad ? 1 : 0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st)) std::printf("FAIL in case: %s\n", name), g_bad++;
}

int main() {
    const std::string two = "4e58485553455231" "0000000000000001 Ana\n4e58485553455231" "0000000000000002 Bia\n";
    run("missing: the first user is written", [](const fs::path& p) {
        CHECK(nx::users_all().size() == 1);
        CHECK(fs::exists(p) && read(p).find("0000000000000001 ") != std::string::npos);
        CHECK(!fs::exists(fs::path(p) += ".tmp"));
    });
    run("read whole: a new user is added to the others", [&](const fs::path& p) {
        put(p, two);
        CHECK(nx::users_all().size() == 2);
        const nx::UserInfo u = nx::user_create();
        CHECK(u.valid() && u.lo == 3);
        CHECK(read(p) == two + "4e584855534552310000000000000003 " + u.nickname + "\n");
    });
    run("CRLF and blank lines are fine", [&](const fs::path& p) {
        put(p, "4e584855534552310000000000000001 Ana\r\n\r\n4e584855534552310000000000000002 Bia\r\n");
        CHECK(nx::users_all().size() == 2 && nx::users_all()[1].nickname == "Bia");
        CHECK(nx::user_create().valid());
    });
    run("a damaged line: the file is kept as it is", [&](const fs::path& p) {
        const std::string text = two + "not a user\n";
        put(p, text);
        CHECK(nx::users_all().size() == 2);
        CHECK(!nx::user_create().valid());
        CHECK(read(p) == text);
    });
    run("nothing readable: the first user is used, and the file is kept", [&](const fs::path& p) {
        put(p, "garbage\n");
        CHECK(nx::users_all().size() == 1);
        CHECK(read(p) == "garbage\n");
    });
    run("a folder in its place: nothing is written", [&](const fs::path& p) {
        fs::create_directories(p);
        CHECK(nx::users_all().size() == 1);
        CHECK(fs::is_directory(p) && !fs::exists(fs::path(p) += ".tmp"));
    });
    run("a file that can't be opened: kept", [&](const fs::path& p) {
        put(p, two);
        fs::permissions(p, fs::perms::none);
        if (std::ifstream(p)) return;  // root reads anything
        CHECK(nx::users_all().size() == 1);
        CHECK(!nx::user_create().valid());
        fs::permissions(p, fs::perms::owner_all);
        CHECK(read(p) == two);
    });
    std::printf("users: %s\n", g_bad ? "FAILED" : "ok");
    return g_bad ? 1 : 0;
}
