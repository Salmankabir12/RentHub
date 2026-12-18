#pragma once
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

struct PasswordHash {
    std::string salt;
    std::string hash;

    static PasswordHash create(std::string_view password) {
        if (password.size() < 12 || password.size() > 128)
            throw std::invalid_argument("Password must be 12-128 bytes");
        Salt bytes{};
        if (RAND_bytes(bytes.data(), bytes.size()) != 1)
            throw std::runtime_error("Could not generate a password salt");
        return {hex(bytes), derive(password, bytes)};
    }

    bool matches(std::string_view password) const {
        if (password.size() > 128 || hash.size() != 64) return false;
        Salt bytes{};
        std::size_t size = 0;
        if (salt.size() != 32 ||
            OPENSSL_hexstr2buf_ex(bytes.data(), bytes.size(), &size, salt.c_str(), '\0') != 1 ||
            size != bytes.size())
            return false;
        const auto candidate = derive(password, bytes);
        return CRYPTO_memcmp(candidate.data(), hash.data(), hash.size()) == 0;
    }

private:
    using Salt = std::array<unsigned char, 16>;
    static constexpr int iterations = 600000;

    template<std::size_t Size>
    static std::string hex(const std::array<unsigned char, Size>& bytes) {
        std::array<char, 2 * Size + 1> text{};
        if (OPENSSL_buf2hexstr_ex(text.data(), text.size(), nullptr, bytes.data(), bytes.size(), '\0') != 1)
            throw std::runtime_error("Could not encode a password hash");
        return text.data();
    }

    static std::string derive(std::string_view password, const Salt& bytes) {
        std::array<unsigned char, 32> key{};
        if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                bytes.data(), bytes.size(), iterations, EVP_sha256(), key.size(), key.data()) != 1)
            throw std::runtime_error("Could not hash the password");
        return hex(key);
    }
};
