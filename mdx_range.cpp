// mdx-range: read Warcraft III MDX geometry vertices and estimate the JASS range.
//
// The tool intentionally measures only mesh geometry from GEOS/VRTX chunks.
// Particle emitters, ribbons, animated texture splats, and animation-time bone
// deformation are not included because they do not have a reliable static radius
// in the binary MDX format. For JASS range checks, the most useful number is the
// maximum horizontal distance from the model origin to any mesh vertex.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

struct Bounds {
    double minX = 0.0;
    double maxX = 0.0;
    double minY = 0.0;
    double maxY = 0.0;
    double minZ = 0.0;
    double maxZ = 0.0;
    double radiusXY = 0.0;
    std::uint64_t vertexCount = 0;

    void AddVertex(float x, float y, float z) {
        const double dx = static_cast<double>(x);
        const double dy = static_cast<double>(y);
        const double dz = static_cast<double>(z);
        const double r = std::sqrt(dx * dx + dy * dy);

        if (vertexCount == 0) {
            minX = maxX = dx;
            minY = maxY = dy;
            minZ = maxZ = dz;
            radiusXY = r;
        } else {
            minX = std::min(minX, dx);
            maxX = std::max(maxX, dx);
            minY = std::min(minY, dy);
            maxY = std::max(maxY, dy);
            minZ = std::min(minZ, dz);
            maxZ = std::max(maxZ, dz);
            radiusXY = std::max(radiusXY, r);
        }

        ++vertexCount;
    }
};

struct Options {
    fs::path inputPath;
    double scale = 1.0;
    bool json = false;
    bool help = false;
};

std::uint32_t ReadU32LE(const std::vector<std::uint8_t>& data, std::size_t offset) {
    if (offset + 4 > data.size()) {
        throw std::runtime_error("Unexpected end of file while reading uint32.");
    }

    return static_cast<std::uint32_t>(data[offset])
        | (static_cast<std::uint32_t>(data[offset + 1]) << 8)
        | (static_cast<std::uint32_t>(data[offset + 2]) << 16)
        | (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

float ReadF32LE(const std::vector<std::uint8_t>& data, std::size_t offset) {
    const std::uint32_t raw = ReadU32LE(data, offset);
    float value = 0.0f;
    static_assert(sizeof(value) == sizeof(raw), "float must be 32-bit");
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

std::string ReadTag(const std::vector<std::uint8_t>& data, std::size_t offset) {
    if (offset + 4 > data.size()) {
        throw std::runtime_error("Unexpected end of file while reading tag.");
    }

    return std::string(reinterpret_cast<const char*>(&data[offset]), 4);
}

bool HasTag(const std::vector<std::uint8_t>& data, std::size_t offset, const char tag[5]) {
    return offset + 4 <= data.size()
        && data[offset] == static_cast<std::uint8_t>(tag[0])
        && data[offset + 1] == static_cast<std::uint8_t>(tag[1])
        && data[offset + 2] == static_cast<std::uint8_t>(tag[2])
        && data[offset + 3] == static_cast<std::uint8_t>(tag[3]);
}

std::vector<std::uint8_t> ReadWholeFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("Could not open input file.");
    }

    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) {
        throw std::runtime_error("Could not determine input file size.");
    }

    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    in.seekg(0, std::ios::beg);
    if (!data.empty()) {
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }

    if (!in && !data.empty()) {
        throw std::runtime_error("Could not read full input file.");
    }

    return data;
}

bool TryReadVRTXAt(const std::vector<std::uint8_t>& data, std::size_t offset, std::size_t limit, Bounds& bounds) {
    if (!HasTag(data, offset, "VRTX") || offset + 8 > limit) {
        return false;
    }

    const std::uint32_t count = ReadU32LE(data, offset + 4);
    const std::size_t bytesPerVertex = 12;
    const std::size_t payloadStart = offset + 8;
    const std::uint64_t byteCount64 = static_cast<std::uint64_t>(count) * bytesPerVertex;

    // Reject impossible candidates when fallback scanning sees the bytes VRTX inside unrelated data.
    if (count == 0 || count > 10'000'000ULL || byteCount64 > std::numeric_limits<std::size_t>::max()) {
        return false;
    }

    const std::size_t byteCount = static_cast<std::size_t>(byteCount64);
    if (payloadStart > limit || byteCount > limit - payloadStart) {
        return false;
    }

    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t vertexOffset = payloadStart + static_cast<std::size_t>(i) * bytesPerVertex;
        const float x = ReadF32LE(data, vertexOffset);
        const float y = ReadF32LE(data, vertexOffset + 4);
        const float z = ReadF32LE(data, vertexOffset + 8);
        bounds.AddVertex(x, y, z);
    }

    return true;
}

void ScanForVRTX(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Bounds& bounds) {
    // Fallback for exporter variants or partially malformed geoset size fields.
    // It only accepts VRTX candidates whose declared payload fits inside the GEOS/geoset boundary.
    for (std::size_t pos = start; pos + 8 <= end; ++pos) {
        if (TryReadVRTXAt(data, pos, end, bounds)) {
            const std::uint32_t count = ReadU32LE(data, pos + 4);
            pos += 8 + static_cast<std::size_t>(count) * 12 - 1;
        }
    }
}

void ParseGeoset(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Bounds& bounds) {
    const std::uint64_t before = bounds.vertexCount;

    // In normal Warcraft III MDX files, VRTX is the first subchunk after the geoset inclusive size.
    if (start + 8 <= end && TryReadVRTXAt(data, start, end, bounds)) {
        return;
    }

    // Some tools insert or reorder metadata. Keep the scan local to this geoset to avoid double counting.
    ScanForVRTX(data, start, end, bounds);

    // If this geoset has no VRTX, leave it alone. The caller will report a global no-geometry error.
    (void)before;
}

void ParseGEOSChunk(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Bounds& bounds) {
    const std::uint64_t beforeGEOS = bounds.vertexCount;
    std::size_t pos = start;

    while (pos + 4 <= end) {
        const std::size_t geosetStart = pos;
        const std::uint32_t inclusiveSize = ReadU32LE(data, pos);

        if (inclusiveSize < 12 || inclusiveSize > end - geosetStart) {
            // A malformed size means we cannot safely step geoset-by-geoset.
            // Scan the remaining GEOS payload once and stop.
            ScanForVRTX(data, pos, end, bounds);
            return;
        }

        const std::size_t geosetEnd = geosetStart + inclusiveSize;
        ParseGeoset(data, geosetStart + 4, geosetEnd, bounds);
        pos = geosetEnd;
    }

    // If strict geoset parsing found nothing, make a constrained pass over the whole GEOS chunk.
    if (bounds.vertexCount == beforeGEOS) {
        ScanForVRTX(data, start, end, bounds);
    }
}

Bounds ParseMDX(const std::vector<std::uint8_t>& data) {
    if (data.size() < 4 || !HasTag(data, 0, "MDLX")) {
        throw std::runtime_error("Input is not a binary Warcraft III MDX file: missing MDLX magic.");
    }

    Bounds bounds;
    bool sawGEOS = false;
    std::size_t pos = 4;

    while (pos + 8 <= data.size()) {
        const std::string tag = ReadTag(data, pos);
        const std::uint32_t chunkSize = ReadU32LE(data, pos + 4);
        const std::size_t payloadStart = pos + 8;

        if (chunkSize > data.size() - payloadStart) {
            std::ostringstream message;
            message << "Chunk " << tag << " declares a size beyond the end of file.";
            throw std::runtime_error(message.str());
        }

        const std::size_t payloadEnd = payloadStart + chunkSize;
        if (tag == "GEOS") {
            sawGEOS = true;
            ParseGEOSChunk(data, payloadStart, payloadEnd, bounds);
        }

        pos = payloadEnd;
    }

    if (!sawGEOS) {
        throw std::runtime_error("No GEOS chunk found. This may be a non-geometry or unsupported model.");
    }

    if (bounds.vertexCount == 0) {
        throw std::runtime_error("No GEOS/VRTX vertices found. Pure particle/ribbon effects cannot produce a precise geometry radius.");
    }

    return bounds;
}

#ifdef _WIN32
std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) {
        return {};
    }

    const int byteCount = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (byteCount <= 0) {
        return "<utf8-conversion-failed>";
    }

    std::string out(static_cast<std::size_t>(byteCount), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), byteCount, nullptr, nullptr);
    return out;
}
#endif

std::string PathToUtf8(const fs::path& path) {
#ifdef _WIN32
    return WideToUtf8(path.wstring());
#else
    return path.u8string();
#endif
}

std::string JsonEscape(const std::string& value) {
    std::ostringstream out;
    for (unsigned char c : value) {
        switch (c) {
        case '\\': out << "\\\\"; break;
        case '"': out << "\\\""; break;
        case '\b': out << "\\b"; break;
        case '\f': out << "\\f"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (c < 0x20) {
                out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
            } else {
                out << static_cast<char>(c);
            }
            break;
        }
    }
    return out.str();
}

void PrintHelp() {
    std::cout
        << "Usage: mdx-range.exe <model.mdx> [--scale 1.0] [--json]\n"
        << "\n"
        << "Reads GEOS/VRTX mesh vertices from a Warcraft III binary MDX model and\n"
        << "prints the default-scale horizontal radius in Warcraft/JASS map units.\n"
        << "\n"
        << "Options:\n"
        << "  --scale <number>  Apply a model scale when computing suggestedJassRange.\n"
        << "  --json            Emit JSON instead of text.\n"
        << "  --help            Show this help.\n";
}

void PrintTextResult(const fs::path& path, const Bounds& bounds, double scale) {
    const double scaledRadius = bounds.radiusXY * scale;

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "file: " << PathToUtf8(path) << "\n";
    std::cout << "vertexCount: " << bounds.vertexCount << "\n";
    std::cout << "scale: " << scale << "\n";
    std::cout << "radiusXY: " << bounds.radiusXY << "\n";
    std::cout << "scaledRadiusXY: " << scaledRadius << "\n";
    std::cout << "suggestedJassRange: " << static_cast<long long>(std::ceil(scaledRadius)) << "\n";
    std::cout << "diameterX: " << (bounds.maxX - bounds.minX) << "\n";
    std::cout << "diameterY: " << (bounds.maxY - bounds.minY) << "\n";
    std::cout << "heightZ: " << (bounds.maxZ - bounds.minZ) << "\n";
    std::cout << "minXYZ: " << bounds.minX << ", " << bounds.minY << ", " << bounds.minZ << "\n";
    std::cout << "maxXYZ: " << bounds.maxX << ", " << bounds.maxY << ", " << bounds.maxZ << "\n";
}

void PrintJsonResult(const fs::path& path, const Bounds& bounds, double scale) {
    const double scaledRadius = bounds.radiusXY * scale;

    std::cout << std::fixed << std::setprecision(6);
    std::cout
        << "{\n"
        << "  \"file\": \"" << JsonEscape(PathToUtf8(path)) << "\",\n"
        << "  \"vertexCount\": " << bounds.vertexCount << ",\n"
        << "  \"scale\": " << scale << ",\n"
        << "  \"radiusXY\": " << bounds.radiusXY << ",\n"
        << "  \"scaledRadiusXY\": " << scaledRadius << ",\n"
        << "  \"suggestedJassRange\": " << static_cast<long long>(std::ceil(scaledRadius)) << ",\n"
        << "  \"diameterX\": " << (bounds.maxX - bounds.minX) << ",\n"
        << "  \"diameterY\": " << (bounds.maxY - bounds.minY) << ",\n"
        << "  \"heightZ\": " << (bounds.maxZ - bounds.minZ) << ",\n"
        << "  \"min\": { \"x\": " << bounds.minX << ", \"y\": " << bounds.minY << ", \"z\": " << bounds.minZ << " },\n"
        << "  \"max\": { \"x\": " << bounds.maxX << ", \"y\": " << bounds.maxY << ", \"z\": " << bounds.maxZ << " }\n"
        << "}\n";
}

template <typename CharT>
std::string ToNarrowForOption(const CharT* value) {
    std::basic_string<CharT> text(value);
    std::string out;
    out.reserve(text.size());
    for (CharT c : text) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

template <typename CharT>
Options ParseOptions(int argc, CharT** argv) {
    Options options;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = ToNarrowForOption(argv[i]);

        if (arg == "--help" || arg == "-h" || arg == "/?") {
            options.help = true;
            continue;
        }

        if (arg == "--json") {
            options.json = true;
            continue;
        }

        if (arg == "--scale") {
            if (i + 1 >= argc) {
                throw std::runtime_error("--scale requires a numeric value.");
            }

            options.scale = std::stod(std::basic_string<CharT>(argv[++i]));
            if (!std::isfinite(options.scale) || options.scale <= 0.0) {
                throw std::runtime_error("--scale must be a positive finite number.");
            }
            continue;
        }

        if (!arg.empty() && arg[0] == '-') {
            throw std::runtime_error("Unknown option: " + arg);
        }

        if (!options.inputPath.empty()) {
            throw std::runtime_error("Only one input MDX path is supported.");
        }

        options.inputPath = fs::path(std::basic_string<CharT>(argv[i]));
    }

    if (!options.help && options.inputPath.empty()) {
        throw std::runtime_error("Missing input MDX path.");
    }

    return options;
}

template <typename CharT>
int Run(int argc, CharT** argv) {
    try {
        const Options options = ParseOptions(argc, argv);
        if (options.help) {
            PrintHelp();
            return 0;
        }

        const std::vector<std::uint8_t> data = ReadWholeFile(options.inputPath);
        const Bounds bounds = ParseMDX(data);

        if (options.json) {
            PrintJsonResult(options.inputPath, bounds, options.scale);
        } else {
            PrintTextResult(options.inputPath, bounds, options.scale);
        }

        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "mdx-range error: " << ex.what() << "\n";
        return 1;
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    return Run(argc, argv);
}
#else
int main(int argc, char** argv) {
    return Run(argc, argv);
}
#endif
