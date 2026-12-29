#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>

namespace proxyq::detail {

    /// \brief Parse dotted decimal only. Leading zeroes would admit ambiguous octal notation.
    inline bool ipv4(std::string_view text, std::array<unsigned, 4>& octets) {
        for (std::size_t i = 0; i < octets.size(); ++i) {
            const auto dot = text.find('.');
            if ((dot == std::string_view::npos) != (i == 3)) return false;
            const auto part = text.substr(0, dot);
            if (part.empty() || part.size() > 3 || (part.size() > 1 && part.front() == '0')) return false;
            const auto end = part.data() + part.size();
            const auto number = std::from_chars(part.data(), end, octets[i]);
            if (number.ec != std::errc{} || number.ptr != end || octets[i] > 255) return false;
            if (i != 3) text.remove_prefix(dot + 1);
        }
        return true;
    }

    /// \brief An IPv4 suffix occupies the last two words of the IPv6 address.
    inline bool read_words(std::string_view text, std::array<unsigned, 8>& words,
                           std::size_t& count, bool allow_suffix) {
        if (text.empty()) return true;
        if (text.back() == ':') return false;
        while (!text.empty()) {
            const auto colon = text.find(':');
            const auto part = text.substr(0, colon);
            if (allow_suffix && colon == std::string_view::npos && part.find('.') != std::string_view::npos) {
                std::array<unsigned, 4> bytes{};
                if (count > 6 || !ipv4(part, bytes)) return false;
                words[count++] = bytes[0] * 256 + bytes[1];
                words[count++] = bytes[2] * 256 + bytes[3];
                break;
            }
            if (part.empty() || part.size() > 4 || count == words.size()) return false;
            const auto end = part.data() + part.size();
            const auto number = std::from_chars(part.data(), end, words[count++], 16);
            if (number.ec != std::errc{} || number.ptr != end) return false;
            if (colon == std::string_view::npos) break;
            text.remove_prefix(colon + 1);
        }
        return true;
    }

    /// \brief Emit lower-case hexadecimal using the first longest run of two or more zero words.
    inline std::string ipv6(std::string_view text) {
        std::array<unsigned, 8> words{};
        std::size_t count = 0;
        const auto gap = text.find("::");
        if (gap == std::string_view::npos) {
            if (!read_words(text, words, count, true) || count != words.size()) return {};
        } else {
            if (!read_words(text.substr(0, gap), words, count, false)) return {};
            const auto left = count;
            if (!read_words(text.substr(gap + 2), words, count, true) || count >= words.size()) return {};
            std::move_backward(words.begin() + left, words.begin() + count, words.end());
            std::fill_n(words.begin() + left, words.size() - count, 0u);
        }

        std::size_t start = words.size(), length = 1;
        for (std::size_t i = 0; i < words.size();) {
            if (words[i]) {
                ++i;
                continue;
            }
            const auto first = i;
            while (i < words.size() && words[i] == 0) ++i;
            if (i - first > length) {
                start = first;
                length = i - first;
            }
        }
        std::string result;
        for (std::size_t i = 0; i < words.size();) {
            if (i == start) {
                result += "::";
                i += length;
            } else {
                if (!result.empty() && result.back() != ':') result += ':';
                char buffer[4];
                const auto digits = std::to_chars(buffer, buffer + sizeof(buffer), words[i++], 16);
                result.append(buffer, digits.ptr);
            }
        }
        return result;
    }

} // namespace proxyq::detail
