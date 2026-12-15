// Starting the game from a Discord join (desktop.cpp registers it): Discord opens discord-<application id>:// for a
// friend's Join when the game is not running, which runs the launcher with --discord-join; the launcher presses Play
// once its home page is up (pages.cpp), and the game gets the join from Discord once it connects.
#pragma once

#include <string>

namespace launcher {

// What Windows runs: the launcher's path in quotes (no quote can be in a Windows path)
inline std::string discord_open_command(const std::string& launcher_exe) {
    return "\"" + launcher_exe + "\" --discord-join";
}

// A hidden entry handling the scheme. Its Exec key quotes the path, escaping " ` $ \ with a backslash, and the file
// format escapes each backslash again.
inline std::string discord_desktop_entry(const std::string& launcher_exe, const std::string& client_id) {
    std::string exe;
    for (char c : launcher_exe) {
        if (c == '"' || c == '`' || c == '$' || c == '\\') exe += "\\\\";
        exe += c;
        if (c == '\\') exe += c;
    }
    return "[Desktop Entry]\nType=Application\nName=Project Dodo (Discord join)\nExec=\"" + exe +
           "\" --discord-join\nMimeType=x-scheme-handler/discord-" + client_id + ";\nNoDisplay=true\n";
}

// Registers discord-<client_id>:// to run this launcher with --discord-join, for the user only (Windows: under
// HKCU\\Software\\Classes; Linux: a hidden application entry and xdg-mime), written only when what is there differs.
// shortcut: not on macOS, whose app bundle has to declare the scheme in its Info.plist (CFBundleURLTypes) when packaged.
bool register_discord_url(const std::string& client_id);

}  // namespace launcher
