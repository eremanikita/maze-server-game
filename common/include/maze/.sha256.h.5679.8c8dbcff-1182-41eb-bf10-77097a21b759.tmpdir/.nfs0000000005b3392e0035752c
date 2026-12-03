#pragma once
// Собственная реализация SHA-256 (без внешних зависимостей).
// Используется для солёного хэша паролей (авторизация).
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace maze {

std::array<uint8_t, 32> sha256(const void* data, size_t n);
std::string sha256_hex(const void* data, size_t n);

// 16 случайных байт в hex (std::random_device) — соль пароля.
std::string gen_salt_hex();

// sha256_hex( salt_hex || password ) — схема хранения паролей.
std::string hash_password(const std::string& salt_hex, const std::string& password);

} // namespace maze
