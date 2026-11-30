#pragma once

#include <cstdint>
#include <string>

[[nodiscard]] std::string sha256(const std::string& input);
[[nodiscard]] std::string sha256(const uint8_t* data, size_t len);