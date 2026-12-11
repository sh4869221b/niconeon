#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace coded {
// Layout of the two exact, SHA-checked QA stimuli made by fixture.py.
// Refuse other AVI layouts. Read only the generated stereo PCM into memory.
inline std::vector<std::int16_t> readPcm(const std::filesystem::path &clip) {
    constexpr unsigned videoFrames = 360, videoBytes = 160 * 90 * 3, pcmBytes = 6400;
    constexpr unsigned moviBytes = 4 + videoFrames * (16 + videoBytes + pcmBytes);
    constexpr unsigned indexBytes = videoFrames * 32;
    constexpr unsigned headerBytes = 312; // Including RIFF and the top-level hdrl list.
    std::ifstream stream(clip, std::ios::binary);
    if (!stream)
        throw std::runtime_error("could not open the copied synthetic clip");
    const auto read = [&](char *dest, std::streamsize count) {
        if (!stream.read(dest, count))
            throw std::runtime_error("short synthetic AVI");
    };
    const auto tag = [&](std::string_view expected) {
        std::array<char, 4> data{};
        read(data.data(), data.size());
        if (std::string_view(data.data(), data.size()) != expected)
            throw std::runtime_error("unexpected synthetic AVI chunk");
    };
    const auto size = [&] {
        std::array<unsigned char, 4> data{};
        read(reinterpret_cast<char *>(data.data()), data.size());
        return unsigned(data[0]) | unsigned(data[1]) << 8 | unsigned(data[2]) << 16 | unsigned(data[3]) << 24;
    };
    tag("RIFF");
    const auto riff = size();
    if (riff + 8 != std::filesystem::file_size(clip) ||
        riff + 8 != headerBytes + 8 + moviBytes + 8 + indexBytes)
        throw std::runtime_error("wrong synthetic AVI length");
    tag("AVI ");
    tag("LIST");
    const auto headers = size();
    if (headers != headerBytes - 20)
        throw std::runtime_error("wrong synthetic AVI header length");
    tag("hdrl");
    stream.seekg(headers - 4, std::ios::cur);
    tag("LIST");
    if (size() != moviBytes)
        throw std::runtime_error("wrong synthetic movie length");
    tag("movi");
    std::vector<std::int16_t> pcm(videoFrames * pcmBytes / sizeof(std::int16_t));
    for (unsigned frame = 0; frame < videoFrames; ++frame) {
        tag("00db");
        if (size() != videoBytes)
            throw std::runtime_error("wrong synthetic video chunk");
        stream.seekg(videoBytes, std::ios::cur);
        tag("01wb");
        if (size() != pcmBytes)
            throw std::runtime_error("wrong synthetic audio chunk");
        read(reinterpret_cast<char *>(pcm.data()) + frame * pcmBytes, pcmBytes);
    }
    tag("idx1");
    if (size() != indexBytes)
        throw std::runtime_error("wrong synthetic index");
    return pcm;
}
} // namespace coded
