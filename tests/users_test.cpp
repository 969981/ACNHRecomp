// The players (runtime/src/users.cpp): the one a start boots into, as the settings screen's Players section picks it,
// and the launcher's save profiles (save_profiles.cpp), which swap islands and leave the players alone.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "save_profiles.h"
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

    // Written by hand, in capitals: still that user.
    std::ofstream(next, std::ios::trunc) << "4E58485553455231000000000000000" << std::hex << second.lo << "\r\n";
    CHECK(same(nx::user_boot(), second));

    // Save profiles: the players are this game folder's, for every island. A switch takes another island in and
    // leaves users.txt, the next start's player and every user's own folder where they are, so the same player plays
    // the other island (a new resident there, when they have none yet), as on a console with two islands.
    {
        namespace sp = nx::save_profiles;
        const std::string r = g_root.string();
        const auto put = [](const fs::path& p, const std::string& data) {
            fs::create_directories(p.parent_path());
            std::ofstream(p, std::ios::binary | std::ios::trunc) << data;
        };
        const auto island = [&](const fs::path& dir, const std::string& name) {  // made up
            put(dir / "main.dat", name + std::string(70000, '.'));
            put(dir / "mainHeader.dat", "h");
            put(dir / "Villager0" / "personal.dat", "p");
            put(dir / "Villager1" / "personal.dat", "p");  // two residents
            put(dir / "landname.dat", name);
        };
        const auto read = [](const fs::path& p) {
            std::ifstream f(p, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), {});
        };
        const fs::path user = g_root / "user", users_txt = g_root / "users.txt";
        island(user / "device_save", "A");
        put(user / "save_4e584855534552310000000000000002" / "x", "second's own");
        nx::user_set_next(second.lo, second.hi);
        const std::string users_before = read(users_txt), next_before = read(next);
        std::string err;
        CHECK(sp::ensure_migrated(r, &err));
        const std::string b = sp::create_empty_profile(r, &err);
        CHECK(!b.empty() && sp::activate_profile(r, b, &err));
        CHECK(read(users_txt) == users_before && read(next) == next_before && same(nx::user_boot(), second));
        island(user / "device_save", "B");
        CHECK(sp::activate_profile(r, "default", &err) && read(user / "device_save" / "landname.dat") == "A");
        CHECK(read(users_txt) == users_before && read(next) == next_before && same(nx::user_boot(), second));
        CHECK(read(user / "save_4e584855534552310000000000000002" / "x") == "second's own");
        for (const char* id : {"default", b.c_str()})  // a profile holds an island, not the players
            CHECK(!fs::exists(user / "profiles" / id / "users.txt") && !fs::exists(user / "profiles" / id / "next_user.txt"));
        nx::user_set_next(first.lo, first.hi);  // picked for the next start whichever island is in play
        CHECK(sp::activate_profile(r, b, &err) && same(nx::user_boot(), first));
        if (!err.empty()) std::printf("profiles: %s\n", err.c_str());
    }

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
