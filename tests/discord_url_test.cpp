// The command Discord runs to start the game for a join (launcher/discord_url.h): the launcher, quoted, with
// --discord-join; on Linux, a hidden application entry that handles Discord's discord-<id>:// links.
#include <cstdio>
#include <string>

#include "discord_url.h"

static int failures = 0;
#define CHECK(c) ((c) ? void() : void((std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++)))

static void command_quotes_spaces() {
    CHECK(launcher::discord_open_command("C:\\Program Files\\Project Dodo\\ACNHRecomp Launcher.exe") ==
          "\"C:\\Program Files\\Project Dodo\\ACNHRecomp Launcher.exe\" --discord-join");
}

static void command_has_flag() {
    const std::string c = launcher::discord_open_command("/opt/ph/launcher");
    CHECK(c.size() > 15 && c.compare(c.size() - 15, 15, " --discord-join") == 0);
}

static void desktop_entry_mime() {
    const std::string e = launcher::discord_desktop_entry("/home/a b/ACNHRecomp Launcher", "123");
    CHECK(e.find("MimeType=x-scheme-handler/discord-123;\n") != std::string::npos);
    CHECK(e.find("Exec=\"/home/a b/ACNHRecomp Launcher\" --discord-join\n") != std::string::npos);
    CHECK(e.find("NoDisplay=true\n") != std::string::npos);
    CHECK(e.rfind("[Desktop Entry]\n", 0) == 0);
}

static void desktop_exec_escapes() {
    // The Exec key's quoting: ", `, $ and \ inside quotes are escaped with a backslash, which the file format escapes again
    const std::string e = launcher::discord_desktop_entry("/x/$a\"b", "1");
    CHECK(e.find("Exec=\"/x/\\\\$a\\\\\"b\" --discord-join\n") != std::string::npos);
    const std::string slash = launcher::discord_desktop_entry("/x/a\\b", "1");
    CHECK(slash.find("Exec=\"/x/a\\\\\\\\b\" --discord-join\n") != std::string::npos);
}

int main() {
    command_quotes_spaces();
    command_has_flag();
    desktop_entry_mime();
    desktop_exec_escapes();
    if (!failures) std::printf("discord_url: ok\n");
    return failures != 0;
}
