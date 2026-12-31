// The launcher's and the menu's look, made from the player's own disc: the game's logo, a cover and a font traced from
// its big letters. None of it is in the download. Returns false and writes nothing when the disc has other pictures.
#pragma once
#include <filesystem>
#include <functional>
#include <string>
bool make_look(const std::function<std::string(const char *path)> &read, const std::filesystem::path &assets);
