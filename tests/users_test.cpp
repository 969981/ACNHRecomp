// The players (runtime/src/users.cpp): the one a start boots into, as the settings screen's Players section picks it.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "users.h"

namespace fs = std::filesystem;

static fs::path g_root;

namespace nx {
void log(const char*, ...) {}
namespace plat {
std::string data_root() { return g_root.string(); }
}  // namespace plat
}  // namespace nx

static int failures = 0;
#define CHECK(c) ((c) ? void() : void((std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++)))

static bool same(const nx::UserInfo& a, const nx::UserInfo& b) { return a.lo == b.lo && a.hi == b.hi; }

int main() {
    g_root = fs::temp_directory_path() / "nx_users_test";
    fs::remove_all(g_root);
    fs::create_directories(g_root);
    const fs::path next = g_root / "user" / "next_user.txt";

    const nx::UserInfo first = nx::users_all().at(0);
    CHECK(nx::users_all().size() == 1 && same(nx::user_boot(), first));
    const nx::UserInfo second = nx::user_create();
    CHECK(second.valid() && !same(second, first) && same(nx::user_boot(), first));  // added, not picked

    nx::user_set_next(second.lo, second.hi);
    CHECK(fs::exists(next) && same(nx::user_boot(), second));
    CHECK(same(nx::user_last_opened(), second));  // nothing opened yet: the boot user
    nx::user_opened(first.lo, first.hi);          // who plays now stays, the next start changes
    CHECK(same(nx::user_last_opened(), first) && same(nx::user_boot(), second));

    std::ofstream(next, std::ios::trunc) << "00000000000000000000000000000099\n";  // a user no longer there
    CHECK(same(nx::user_boot(), first));
    std::ofstream(next, std::ios::trunc) << "";
    CHECK(same(nx::user_boot(), first));

    nx::user_set_next(second.lo, second.hi);
#if defined(_WIN32)
    _putenv_s("NX_USER", "1");
#else
    setenv("NX_USER", "1", 1);
#endif
    CHECK(same(nx::user_boot(), first));  // the environment wins

    fs::remove_all(g_root);
    if (failures) std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
