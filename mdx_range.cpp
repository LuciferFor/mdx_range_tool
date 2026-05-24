// mdx-range: estimate Warcraft III MDX model range in JASS map units.
//
// The default mode now estimates the visible textured radius, which is much
// closer to in-game ground decals than a raw mesh-vertex radius. Geometry-only
// mode is still available for solid models and for debugging exporter data.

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
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <objbase.h>
#include <windows.h>
#include <wincodec.h>
#endif

namespace fs = std::filesystem;

namespace {

struct Vec2 {
    double u = 0.0;
    double v = 0.0;
};

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct Bounds {
    double minX = 0.0;
    double maxX = 0.0;
    double minY = 0.0;
    double maxY = 0.0;
    double minZ = 0.0;
    double maxZ = 0.0;
    double radiusXY = 0.0;
    std::uint64_t pointCount = 0;

    void AddPoint(double x, double y, double z) {
        const double r = std::sqrt(x * x + y * y);

        if (pointCount == 0) {
            minX = maxX = x;
            minY = maxY = y;
            minZ = maxZ = z;
            radiusXY = r;
        } else {
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
            minZ = std::min(minZ, z);
            maxZ = std::max(maxZ, z);
            radiusXY = std::max(radiusXY, r);
        }

        ++pointCount;
    }
};

struct TextureRef {
    std::uint32_t replaceableId = 0;
    std::string path;
    std::uint32_t flags = 0;
};

struct MaterialLayer {
    std::uint32_t filterMode = 0;
    std::uint32_t textureId = std::numeric_limits<std::uint32_t>::max();
};

struct Material {
    std::vector<MaterialLayer> layers;
};

struct Geoset {
    std::vector<Vec3> vertices;
    std::vector<Vec2> uvs;
    std::vector<std::uint16_t> indices;
    std::uint32_t materialId = std::numeric_limits<std::uint32_t>::max();
};

struct ParticleEmitter2 {
    std::string name;
    std::int32_t objectId = -1;
    std::int32_t parentId = -1;
    Vec3 pivot;
    double speed = 0.0;
    double variation = 0.0;
    double latitude = 0.0;
    double gravity = 0.0;
    double lifespan = 0.0;
    double emissionRate = 0.0;
    double length = 0.0;
    double width = 0.0;
    double tailLength = 0.0;
    double time = 0.0;
    double maxSegmentScaling = 0.0;
    double maxAnimatedEmissionRate = 0.0;
    bool hasEmissionRateTrack = false;
    bool squirt = false;
};

struct Model {
    std::vector<TextureRef> textures;
    std::vector<Material> materials;
    std::vector<Geoset> geosets;
    std::vector<Vec3> pivots;
    std::vector<ParticleEmitter2> particleEmitter2s;
    Bounds geometry;
    std::uint64_t vertexCount = 0;
};

struct Image {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
    bool hasMeaningfulAlpha = false;

    bool VisibleAt(double u, double v, std::uint8_t threshold) const {
        if (width == 0 || height == 0 || rgba.empty()) {
            return false;
        }

        // Warcraft textures normally wrap. Keep exact 1.0 on the last texel so
        // full-quad UVs do not jump to the opposite edge during edge sampling.
        auto wrapUv = [](double value) -> double {
            if (value >= 0.0 && value <= 1.0) {
                return value;
            }
            value = value - std::floor(value);
            if (value < 0.0) {
                value += 1.0;
            }
            return value;
        };

        u = wrapUv(u);
        v = wrapUv(v);

        const auto x = static_cast<std::uint32_t>(std::clamp(std::llround(u * (width - 1)), 0LL, static_cast<long long>(width - 1)));
        const auto y = static_cast<std::uint32_t>(std::clamp(std::llround(v * (height - 1)), 0LL, static_cast<long long>(height - 1)));
        const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4;

        const std::uint8_t r = rgba[offset + 0];
        const std::uint8_t g = rgba[offset + 1];
        const std::uint8_t b = rgba[offset + 2];
        const std::uint8_t a = rgba[offset + 3];

        if (hasMeaningfulAlpha) {
            return a > threshold;
        }

        // Many Warcraft III BLP decals use additive black backgrounds instead
        // of a real alpha channel. In that case black is visually invisible, so
        // brightness is the best practical visibility proxy.
        return std::max({ r, g, b }) > threshold;
    }
};

struct VisualResult {
    Bounds visual;
    Bounds textured;
    Bounds particles;
    std::uint64_t sampleCount = 0;
    std::uint32_t particleEmitter2EstimatedCount = 0;
    std::vector<std::string> warnings;
};

struct Options {
    fs::path inputPath;
    fs::path textureRoot;
    double scale = 1.0;
    int alphaThreshold = 16;
    bool json = false;
    bool help = false;
    bool geometryOnly = false;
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

std::uint16_t ReadU16LE(const std::vector<std::uint8_t>& data, std::size_t offset) {
    if (offset + 2 > data.size()) {
        throw std::runtime_error("Unexpected end of file while reading uint16.");
    }

    return static_cast<std::uint16_t>(data[offset])
        | (static_cast<std::uint16_t>(data[offset + 1]) << 8);
}

std::int32_t ReadI32LE(const std::vector<std::uint8_t>& data, std::size_t offset) {
    const std::uint32_t raw = ReadU32LE(data, offset);
    std::int32_t value = 0;
    static_assert(sizeof(value) == sizeof(raw), "int32_t must be 32-bit");
    std::memcpy(&value, &raw, sizeof(value));
    return value;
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

std::string ReadNullTerminatedAscii(const std::vector<std::uint8_t>& data, std::size_t offset, std::size_t maxLength) {
    if (offset + maxLength > data.size()) {
        throw std::runtime_error("Unexpected end of file while reading string.");
    }

    std::size_t length = 0;
    while (length < maxLength && data[offset + length] != 0) {
        ++length;
    }

    return std::string(reinterpret_cast<const char*>(&data[offset]), length);
}

bool FitsPayload(std::size_t offset, std::size_t count, std::size_t bytesPerItem, std::size_t limit) {
    if (offset + 8 > limit) {
        return false;
    }

    const std::uint64_t byteCount64 = static_cast<std::uint64_t>(count) * bytesPerItem;
    if (byteCount64 > std::numeric_limits<std::size_t>::max()) {
        return false;
    }

    const std::size_t payloadStart = offset + 8;
    const std::size_t byteCount = static_cast<std::size_t>(byteCount64);
    return payloadStart <= limit && byteCount <= limit - payloadStart;
}

void ParseTextures(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Model& model) {
    constexpr std::size_t textureRecordSize = 268;
    if ((end - start) % textureRecordSize != 0) {
        throw std::runtime_error("TEXS chunk size is not a multiple of 268 bytes.");
    }

    for (std::size_t pos = start; pos < end; pos += textureRecordSize) {
        TextureRef texture;
        texture.replaceableId = ReadU32LE(data, pos);
        texture.path = ReadNullTerminatedAscii(data, pos + 4, 260);
        texture.flags = ReadU32LE(data, pos + 264);
        model.textures.push_back(texture);
    }
}

void ParseMaterials(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Model& model) {
    std::size_t pos = start;
    while (pos + 4 <= end) {
        const std::size_t materialStart = pos;
        const std::uint32_t materialSize = ReadU32LE(data, pos);
        if (materialSize < 12 || materialSize > end - materialStart) {
            throw std::runtime_error("MTLS material declares an invalid size.");
        }

        const std::size_t materialEnd = materialStart + materialSize;
        Material material;

        for (std::size_t scan = materialStart + 4; scan + 8 <= materialEnd; ++scan) {
            if (!HasTag(data, scan, "LAYS")) {
                continue;
            }

            const std::uint32_t layerCount = ReadU32LE(data, scan + 4);
            std::size_t layerPos = scan + 8;
            for (std::uint32_t i = 0; i < layerCount && layerPos + 28 <= materialEnd; ++i) {
                const std::uint32_t layerSize = ReadU32LE(data, layerPos);
                if (layerSize < 28 || layerSize > materialEnd - layerPos) {
                    break;
                }

                MaterialLayer layer;
                layer.filterMode = ReadU32LE(data, layerPos + 4);
                layer.textureId = ReadU32LE(data, layerPos + 12);
                material.layers.push_back(layer);
                layerPos += layerSize;
            }
            break;
        }

        model.materials.push_back(std::move(material));
        pos = materialEnd;
    }
}

bool TryReadVertices(const std::vector<std::uint8_t>& data, std::size_t offset, std::size_t limit, Geoset& geoset) {
    if (!HasTag(data, offset, "VRTX") || !FitsPayload(offset, ReadU32LE(data, offset + 4), 12, limit)) {
        return false;
    }

    const std::uint32_t count = ReadU32LE(data, offset + 4);
    if (count == 0 || count > 10'000'000U) {
        return false;
    }

    geoset.vertices.clear();
    geoset.vertices.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t vertexOffset = offset + 8 + static_cast<std::size_t>(i) * 12;
        geoset.vertices.push_back({
            ReadF32LE(data, vertexOffset),
            ReadF32LE(data, vertexOffset + 4),
            ReadF32LE(data, vertexOffset + 8),
        });
    }
    return true;
}

bool TryReadIndices(const std::vector<std::uint8_t>& data, std::size_t offset, std::size_t limit, Geoset& geoset) {
    if (!HasTag(data, offset, "PVTX") || !FitsPayload(offset, ReadU32LE(data, offset + 4), 2, limit)) {
        return false;
    }

    const std::uint32_t count = ReadU32LE(data, offset + 4);
    if (count == 0 || count > 30'000'000U) {
        return false;
    }

    geoset.indices.clear();
    geoset.indices.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        geoset.indices.push_back(ReadU16LE(data, offset + 8 + static_cast<std::size_t>(i) * 2));
    }
    return true;
}

bool TryReadUvs(const std::vector<std::uint8_t>& data, std::size_t offset, std::size_t limit, Geoset& geoset) {
    if (!HasTag(data, offset, "UVBS") || !FitsPayload(offset, ReadU32LE(data, offset + 4), 8, limit)) {
        return false;
    }

    const std::uint32_t count = ReadU32LE(data, offset + 4);
    if (count == 0 || count > 10'000'000U) {
        return false;
    }

    // Use the first UV set. Warcraft effects normally put decal UVs in set 0.
    if (!geoset.uvs.empty()) {
        return true;
    }

    geoset.uvs.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t uvOffset = offset + 8 + static_cast<std::size_t>(i) * 8;
        geoset.uvs.push_back({ ReadF32LE(data, uvOffset), ReadF32LE(data, uvOffset + 4) });
    }
    return true;
}

void ParseGeoset(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Model& model) {
    Geoset geoset;

    for (std::size_t pos = start; pos + 8 <= end; ++pos) {
        if (TryReadVertices(data, pos, end, geoset)) {
            const std::uint32_t count = ReadU32LE(data, pos + 4);
            pos += 8 + static_cast<std::size_t>(count) * 12 - 1;
            continue;
        }

        if (TryReadIndices(data, pos, end, geoset)) {
            const std::uint32_t count = ReadU32LE(data, pos + 4);
            pos += 8 + static_cast<std::size_t>(count) * 2 - 1;
            continue;
        }

        if (TryReadUvs(data, pos, end, geoset)) {
            const std::uint32_t count = ReadU32LE(data, pos + 4);
            pos += 8 + static_cast<std::size_t>(count) * 8 - 1;
            continue;
        }

        // MATS is followed by the geoset material id in Warcraft III MDX.
        if (HasTag(data, pos, "MATS")) {
            const std::uint32_t count = ReadU32LE(data, pos + 4);
            if (FitsPayload(pos, count, 4, end)) {
                const std::size_t afterMats = pos + 8 + static_cast<std::size_t>(count) * 4;
                if (afterMats + 4 <= end) {
                    geoset.materialId = ReadU32LE(data, afterMats);
                }
                pos = afterMats - 1;
            }
        }
    }

    for (const Vec3& vertex : geoset.vertices) {
        model.geometry.AddPoint(vertex.x, vertex.y, vertex.z);
    }
    model.vertexCount += geoset.vertices.size();

    if (!geoset.vertices.empty()) {
        model.geosets.push_back(std::move(geoset));
    }
}

void ParseGEOSChunk(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Model& model) {
    std::size_t pos = start;

    while (pos + 4 <= end) {
        const std::size_t geosetStart = pos;
        const std::uint32_t inclusiveSize = ReadU32LE(data, pos);

        if (inclusiveSize < 12 || inclusiveSize > end - geosetStart) {
            throw std::runtime_error("GEOS geoset declares an invalid size.");
        }

        const std::size_t geosetEnd = geosetStart + inclusiveSize;
        ParseGeoset(data, geosetStart + 4, geosetEnd, model);
        pos = geosetEnd;
    }
}

void ParsePivots(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Model& model) {
    constexpr std::size_t pivotSize = 12;
    if ((end - start) % pivotSize != 0) {
        throw std::runtime_error("PIVT chunk size is not a multiple of 12 bytes.");
    }

    for (std::size_t pos = start; pos < end; pos += pivotSize) {
        model.pivots.push_back({
            ReadF32LE(data, pos),
            ReadF32LE(data, pos + 4),
            ReadF32LE(data, pos + 8),
        });
    }
}

bool TryApplyParticleEmitter2ScalarTrack(
    const std::vector<std::uint8_t>& data,
    std::size_t offset,
    std::size_t limit,
    const char tag[5],
    double& maxValue,
    bool* found,
    std::size_t& trackEnd) {
    if (!HasTag(data, offset, tag) || offset + 16 > limit) {
        return false;
    }

    const std::uint32_t trackCount = ReadU32LE(data, offset + 4);
    const std::uint32_t interpolationType = ReadU32LE(data, offset + 8);
    if (trackCount > 1'000'000U || interpolationType > 3U) {
        return false;
    }

    const std::size_t valuesPerTrack = interpolationType > 1U ? 3 : 1;
    const std::size_t bytesPerTrack = 4 + valuesPerTrack * 4;
    const std::size_t payloadStart = offset + 16;
    const std::uint64_t payloadBytes64 = static_cast<std::uint64_t>(trackCount) * bytesPerTrack;
    if (payloadBytes64 > std::numeric_limits<std::size_t>::max()) {
        return false;
    }

    const std::size_t payloadBytes = static_cast<std::size_t>(payloadBytes64);
    if (payloadStart > limit || payloadBytes > limit - payloadStart) {
        return false;
    }

    for (std::uint32_t i = 0; i < trackCount; ++i) {
        const std::size_t valueOffset = payloadStart + static_cast<std::size_t>(i) * bytesPerTrack + 4;
        const double value = ReadF32LE(data, valueOffset);
        if (std::isfinite(value)) {
            maxValue = std::max(maxValue, value);
        }
    }

    if (found != nullptr) {
        *found = true;
    }
    trackEnd = payloadStart + payloadBytes;
    return true;
}

void ScanParticleEmitter2Tracks(
    const std::vector<std::uint8_t>& data,
    std::size_t start,
    std::size_t end,
    ParticleEmitter2& emitter) {
    for (std::size_t pos = start; pos + 16 <= end; ++pos) {
        std::size_t trackEnd = pos + 1;

        if (TryApplyParticleEmitter2ScalarTrack(data, pos, end, "KP2E", emitter.maxAnimatedEmissionRate, &emitter.hasEmissionRateTrack, trackEnd)) {
            pos = trackEnd - 1;
            continue;
        }

        if (TryApplyParticleEmitter2ScalarTrack(data, pos, end, "KP2S", emitter.speed, nullptr, trackEnd)) {
            pos = trackEnd - 1;
            continue;
        }

        if (TryApplyParticleEmitter2ScalarTrack(data, pos, end, "KP2L", emitter.latitude, nullptr, trackEnd)) {
            pos = trackEnd - 1;
            continue;
        }

        if (TryApplyParticleEmitter2ScalarTrack(data, pos, end, "KP2N", emitter.length, nullptr, trackEnd)) {
            pos = trackEnd - 1;
            continue;
        }

        if (TryApplyParticleEmitter2ScalarTrack(data, pos, end, "KP2W", emitter.width, nullptr, trackEnd)) {
            pos = trackEnd - 1;
            continue;
        }
    }
}

void ResolveParticleEmitter2Pivots(Model& model) {
    for (ParticleEmitter2& emitter : model.particleEmitter2s) {
        if (emitter.objectId >= 0 && static_cast<std::size_t>(emitter.objectId) < model.pivots.size()) {
            emitter.pivot = model.pivots[static_cast<std::size_t>(emitter.objectId)];
        }
    }
}

void ParseParticleEmitter2Chunk(const std::vector<std::uint8_t>& data, std::size_t start, std::size_t end, Model& model) {
    constexpr std::size_t minNodeSize = 96;
    constexpr std::size_t fixedEmitterBytes = 171;
    std::size_t pos = start;

    while (pos + 4 <= end) {
        const std::size_t emitterStart = pos;
        const std::uint32_t inclusiveSize = ReadU32LE(data, pos);
        if (inclusiveSize < 4 + minNodeSize + fixedEmitterBytes || inclusiveSize > end - emitterStart) {
            throw std::runtime_error("PRE2 ParticleEmitter2 declares an invalid size.");
        }

        const std::size_t emitterEnd = emitterStart + inclusiveSize;
        const std::size_t nodeStart = emitterStart + 4;
        const std::uint32_t nodeSize = ReadU32LE(data, nodeStart);
        if (nodeSize < minNodeSize || nodeSize > emitterEnd - nodeStart || nodeStart + nodeSize + fixedEmitterBytes > emitterEnd) {
            throw std::runtime_error("PRE2 ParticleEmitter2 node declares an invalid size.");
        }

        const std::size_t fixedStart = nodeStart + nodeSize;

        ParticleEmitter2 emitter;
        emitter.name = ReadNullTerminatedAscii(data, nodeStart + 4, 80);
        emitter.objectId = ReadI32LE(data, nodeStart + 84);
        emitter.parentId = ReadI32LE(data, nodeStart + 88);
        emitter.speed = ReadF32LE(data, fixedStart);
        emitter.variation = ReadF32LE(data, fixedStart + 4);
        emitter.latitude = ReadF32LE(data, fixedStart + 8);
        emitter.gravity = ReadF32LE(data, fixedStart + 12);
        emitter.lifespan = ReadF32LE(data, fixedStart + 16);
        emitter.emissionRate = ReadF32LE(data, fixedStart + 20);
        emitter.length = ReadF32LE(data, fixedStart + 24);
        emitter.width = ReadF32LE(data, fixedStart + 28);
        emitter.tailLength = ReadF32LE(data, fixedStart + 48);
        emitter.time = ReadF32LE(data, fixedStart + 52);

        const double segmentScale0 = std::abs(static_cast<double>(ReadF32LE(data, fixedStart + 95)));
        const double segmentScale1 = std::abs(static_cast<double>(ReadF32LE(data, fixedStart + 99)));
        const double segmentScale2 = std::abs(static_cast<double>(ReadF32LE(data, fixedStart + 103)));
        emitter.maxSegmentScaling = std::max({ segmentScale0, segmentScale1, segmentScale2 });
        emitter.squirt = ReadU32LE(data, fixedStart + 159) != 0;

        ScanParticleEmitter2Tracks(data, fixedStart + fixedEmitterBytes, emitterEnd, emitter);
        model.particleEmitter2s.push_back(std::move(emitter));
        pos = emitterEnd;
    }
}

Model ParseMDX(const std::vector<std::uint8_t>& data) {
    if (data.size() < 4 || !HasTag(data, 0, "MDLX")) {
        throw std::runtime_error("Input is not a binary Warcraft III MDX file: missing MDLX magic.");
    }

    Model model;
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
        if (tag == "TEXS") {
            ParseTextures(data, payloadStart, payloadEnd, model);
        } else if (tag == "MTLS") {
            ParseMaterials(data, payloadStart, payloadEnd, model);
        } else if (tag == "GEOS") {
            sawGEOS = true;
            ParseGEOSChunk(data, payloadStart, payloadEnd, model);
        } else if (tag == "PIVT") {
            ParsePivots(data, payloadStart, payloadEnd, model);
        } else if (tag == "PRE2") {
            ParseParticleEmitter2Chunk(data, payloadStart, payloadEnd, model);
        }

        pos = payloadEnd;
    }

    ResolveParticleEmitter2Pivots(model);

    if (!sawGEOS && model.particleEmitter2s.empty()) {
        throw std::runtime_error("No GEOS chunk found. This may be a non-geometry or unsupported model.");
    }

    if (model.vertexCount == 0 && model.particleEmitter2s.empty()) {
        throw std::runtime_error("No GEOS/VRTX vertices found. Pure particle/ribbon effects cannot produce a precise geometry radius.");
    }

    return model;
}

#ifdef _WIN32
struct ComScope {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
};

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr != nullptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

Image DecodeJpegBytesWithWic(const std::vector<std::uint8_t>& jpegBytes) {
    if (jpegBytes.empty()) {
        throw std::runtime_error("Empty JPEG payload.");
    }

    ComScope com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE) {
        throw std::runtime_error("Could not initialize COM for WIC JPEG decoding.");
    }

    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        throw std::runtime_error("Could not create WIC imaging factory.");
    }

    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) {
        hr = stream->InitializeFromMemory(const_cast<BYTE*>(reinterpret_cast<const BYTE*>(jpegBytes.data())), static_cast<DWORD>(jpegBytes.size()));
    }
    if (SUCCEEDED(hr)) {
        hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    }
    if (SUCCEEDED(hr)) {
        hr = decoder->GetFrame(0, &frame);
    }
    if (SUCCEEDED(hr)) {
        hr = factory->CreateFormatConverter(&converter);
    }
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }

    Image image;
    if (SUCCEEDED(hr)) {
        UINT width = 0;
        UINT height = 0;
        hr = converter->GetSize(&width, &height);
        if (SUCCEEDED(hr)) {
            image.width = width;
            image.height = height;
            const UINT stride = width * 4;
            image.rgba.resize(static_cast<std::size_t>(stride) * height);
            hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(image.rgba.size()), image.rgba.data());
        }
    }

    SafeRelease(converter);
    SafeRelease(frame);
    SafeRelease(decoder);
    SafeRelease(stream);
    SafeRelease(factory);

    if (FAILED(hr)) {
        throw std::runtime_error("WIC could not decode reconstructed BLP JPEG data.");
    }

    image.hasMeaningfulAlpha = false;
    return image;
}
#else
Image DecodeJpegBytesWithWic(const std::vector<std::uint8_t>&) {
    throw std::runtime_error("JPEG-compressed BLP decoding is only implemented on Windows via WIC.");
}
#endif

Image DecodePalettedBlp1(const std::vector<std::uint8_t>& data, std::uint32_t alphaBits, std::uint32_t width, std::uint32_t height, std::uint32_t mipOffset) {
    constexpr std::size_t paletteOffset = 156;
    constexpr std::size_t paletteBytes = 256 * 4;
    const std::size_t pixelCount = static_cast<std::size_t>(width) * height;

    if (paletteOffset + paletteBytes > data.size() || mipOffset + pixelCount > data.size()) {
        throw std::runtime_error("Paletted BLP1 payload is truncated.");
    }

    Image image;
    image.width = width;
    image.height = height;
    image.rgba.resize(pixelCount * 4);
    image.hasMeaningfulAlpha = alphaBits > 0;

    const std::size_t alphaOffset = mipOffset + pixelCount;
    for (std::size_t i = 0; i < pixelCount; ++i) {
        const std::uint8_t index = data[mipOffset + i];
        const std::size_t paletteEntry = paletteOffset + static_cast<std::size_t>(index) * 4;
        const std::uint8_t b = data[paletteEntry + 0];
        const std::uint8_t g = data[paletteEntry + 1];
        const std::uint8_t r = data[paletteEntry + 2];
        std::uint8_t a = 255;

        if (alphaBits == 8) {
            if (alphaOffset + i >= data.size()) {
                throw std::runtime_error("Paletted BLP1 alpha payload is truncated.");
            }
            a = data[alphaOffset + i];
        } else if (alphaBits == 4) {
            const std::size_t byteOffset = alphaOffset + i / 2;
            if (byteOffset >= data.size()) {
                throw std::runtime_error("Paletted BLP1 4-bit alpha payload is truncated.");
            }
            const std::uint8_t packed = data[byteOffset];
            const std::uint8_t nibble = (i % 2 == 0) ? (packed & 0x0F) : ((packed >> 4) & 0x0F);
            a = static_cast<std::uint8_t>(nibble * 17);
        } else if (alphaBits == 1) {
            const std::size_t byteOffset = alphaOffset + i / 8;
            if (byteOffset >= data.size()) {
                throw std::runtime_error("Paletted BLP1 1-bit alpha payload is truncated.");
            }
            a = (data[byteOffset] & (1 << (i % 8))) ? 255 : 0;
        }

        const std::size_t out = i * 4;
        image.rgba[out + 0] = r;
        image.rgba[out + 1] = g;
        image.rgba[out + 2] = b;
        image.rgba[out + 3] = a;
    }

    return image;
}

Image DecodeBlp1(const fs::path& path) {
    const std::vector<std::uint8_t> data = ReadWholeFile(path);
    if (data.size() < 160 || !HasTag(data, 0, "BLP1")) {
        throw std::runtime_error("Texture is not a supported BLP1 file.");
    }

    const std::uint32_t compression = ReadU32LE(data, 4);
    const std::uint32_t alphaBits = ReadU32LE(data, 8);
    const std::uint32_t width = ReadU32LE(data, 12);
    const std::uint32_t height = ReadU32LE(data, 16);
    const std::uint32_t mipOffset = ReadU32LE(data, 28);
    const std::uint32_t mipSize = ReadU32LE(data, 92);

    if (width == 0 || height == 0 || mipOffset == 0 || mipSize == 0) {
        throw std::runtime_error("BLP1 texture has no usable first mip level.");
    }

    if (compression == 0) {
        const std::uint32_t jpegHeaderSize = ReadU32LE(data, 156);
        const std::size_t jpegHeaderOffset = 160;
        if (jpegHeaderOffset + jpegHeaderSize > data.size() || mipOffset + mipSize > data.size()) {
            throw std::runtime_error("JPEG-compressed BLP1 payload is truncated.");
        }

        std::vector<std::uint8_t> jpegBytes;
        jpegBytes.reserve(static_cast<std::size_t>(jpegHeaderSize) + mipSize);
        jpegBytes.insert(jpegBytes.end(), data.begin() + jpegHeaderOffset, data.begin() + jpegHeaderOffset + jpegHeaderSize);
        jpegBytes.insert(jpegBytes.end(), data.begin() + mipOffset, data.begin() + mipOffset + mipSize);
        Image image = DecodeJpegBytesWithWic(jpegBytes);
        return image;
    }

    if (compression == 1) {
        return DecodePalettedBlp1(data, alphaBits, width, height, mipOffset);
    }

    throw std::runtime_error("Unsupported BLP1 compression mode.");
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

fs::path Utf8ToPath(const std::string& value) {
    if (value.empty()) {
        return {};
    }

    const int charCount = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (charCount <= 0) {
        return fs::path(value);
    }

    std::wstring out(static_cast<std::size_t>(charCount), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), charCount);
    return fs::path(out);
}
#endif

std::string PathToUtf8(const fs::path& path) {
#ifdef _WIN32
    return WideToUtf8(path.wstring());
#else
    return path.u8string();
#endif
}

fs::path TexturePathToPath(const std::string& value) {
    std::string normalized = value;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
#ifdef _WIN32
    return Utf8ToPath(normalized);
#else
    return fs::path(normalized);
#endif
}

fs::path FileNameOnly(const fs::path& path) {
    return path.filename();
}

std::optional<fs::path> ResolveTexturePath(const fs::path& modelPath, const Options& options, const std::string& texturePath) {
    if (texturePath.empty()) {
        return std::nullopt;
    }

    const fs::path textureRelative = TexturePathToPath(texturePath);
    const fs::path fileName = FileNameOnly(textureRelative);
    const fs::path modelDir = modelPath.parent_path();
    const fs::path currentDir = fs::current_path();

    std::vector<fs::path> candidates;
    if (!options.textureRoot.empty()) {
        candidates.push_back(options.textureRoot / textureRelative);
        candidates.push_back(options.textureRoot / fileName);
        candidates.push_back(options.textureRoot / "war3mapImported" / fileName);
        candidates.push_back(options.textureRoot / "war3mapimported" / fileName);
    }

    candidates.push_back(modelDir / textureRelative);
    candidates.push_back(modelDir / fileName);
    candidates.push_back(modelDir / "war3mapImported" / fileName);
    candidates.push_back(modelDir / "war3mapimported" / fileName);
    candidates.push_back(currentDir / textureRelative);
    candidates.push_back(currentDir / fileName);
    candidates.push_back(currentDir / "war3mapImported" / fileName);
    candidates.push_back(currentDir / "war3mapimported" / fileName);

    for (const fs::path& candidate : candidates) {
        std::error_code ec;
        if (fs::exists(candidate, ec) && !fs::is_directory(candidate, ec)) {
            return candidate;
        }
    }

    return std::nullopt;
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

std::vector<const Image*> LoadLayerImages(
    const Model& model,
    const Geoset& geoset,
    const std::unordered_map<std::uint32_t, Image>& imageCache) {
    std::vector<const Image*> images;
    if (geoset.materialId >= model.materials.size()) {
        return images;
    }

    for (const MaterialLayer& layer : model.materials[geoset.materialId].layers) {
        if (layer.textureId >= model.textures.size()) {
            continue;
        }
        const auto found = imageCache.find(layer.textureId);
        if (found != imageCache.end()) {
            images.push_back(&found->second);
        }
    }
    return images;
}

bool AnyLayerVisible(const std::vector<const Image*>& images, double u, double v, std::uint8_t threshold) {
    for (const Image* image : images) {
        if (image != nullptr && image->VisibleAt(u, v, threshold)) {
            return true;
        }
    }
    return false;
}

double FiniteOrZero(double value) {
    return std::isfinite(value) ? value : 0.0;
}

bool ParticleEmitter2CanEmit(const ParticleEmitter2& emitter) {
    return FiniteOrZero(emitter.emissionRate) > 0.0
        || FiniteOrZero(emitter.maxAnimatedEmissionRate) > 0.0
        || emitter.squirt;
}

double ParticleEmitter2HorizontalVelocityFactor(double latitudeDegrees) {
    constexpr double pi = 3.14159265358979323846;
    const double latitude = std::clamp(std::abs(FiniteOrZero(latitudeDegrees)), 0.0, 180.0);
    if (latitude >= 90.0) {
        return 1.0;
    }

    return std::sin(latitude * pi / 180.0);
}

double EstimateParticleEmitter2RadiusXY(const ParticleEmitter2& emitter) {
    const double length = std::abs(FiniteOrZero(emitter.length));
    const double width = std::abs(FiniteOrZero(emitter.width));
    const double emitterFootprintRadius = std::hypot(length, width) * 0.5;
    const double billboardRadius = std::abs(FiniteOrZero(emitter.maxSegmentScaling)) * 0.5;

    const double speed = std::abs(FiniteOrZero(emitter.speed));
    const double lifespan = std::max(0.0, FiniteOrZero(emitter.lifespan));
    const double travelRadius = speed * lifespan * ParticleEmitter2HorizontalVelocityFactor(emitter.latitude);

    return emitterFootprintRadius + billboardRadius + travelRadius;
}

void AddDiscXY(Bounds& bounds, const Vec3& center, double radiusXY, double halfHeight) {
    if (!std::isfinite(radiusXY) || radiusXY < 0.0) {
        return;
    }

    const double z0 = center.z - std::max(0.0, FiniteOrZero(halfHeight));
    const double z1 = center.z + std::max(0.0, FiniteOrZero(halfHeight));

    bounds.AddPoint(center.x - radiusXY, center.y, z0);
    bounds.AddPoint(center.x + radiusXY, center.y, z1);
    bounds.AddPoint(center.x, center.y - radiusXY, z0);
    bounds.AddPoint(center.x, center.y + radiusXY, z1);

    // Cardinal samples update the box; this keeps the circular radius correct
    // when the emitter pivot is offset from the model origin.
    bounds.radiusXY = std::max(bounds.radiusXY, std::hypot(center.x, center.y) + radiusXY);
}

VisualResult ComputeVisibleBounds(const Model& model, const Options& options) {
    VisualResult result;
    std::unordered_map<std::uint32_t, Image> imageCache;

    for (std::uint32_t textureId = 0; textureId < model.textures.size(); ++textureId) {
        const TextureRef& texture = model.textures[textureId];
        if (texture.path.empty()) {
            continue;
        }

        const std::optional<fs::path> resolved = ResolveTexturePath(options.inputPath, options, texture.path);
        if (!resolved.has_value()) {
            result.warnings.push_back("Missing texture: " + texture.path);
            continue;
        }

        try {
            imageCache.emplace(textureId, DecodeBlp1(*resolved));
        } catch (const std::exception& ex) {
            result.warnings.push_back("Could not decode texture " + PathToUtf8(*resolved) + ": " + ex.what());
        }
    }

    const std::uint8_t threshold = static_cast<std::uint8_t>(std::clamp(options.alphaThreshold, 0, 255));

    for (const Geoset& geoset : model.geosets) {
        if (geoset.vertices.empty() || geoset.uvs.size() != geoset.vertices.size() || geoset.indices.size() < 3) {
            continue;
        }

        const std::vector<const Image*> images = LoadLayerImages(model, geoset, imageCache);
        if (images.empty()) {
            continue;
        }

        for (std::size_t i = 0; i + 2 < geoset.indices.size(); i += 3) {
            const std::uint16_t ia = geoset.indices[i + 0];
            const std::uint16_t ib = geoset.indices[i + 1];
            const std::uint16_t ic = geoset.indices[i + 2];
            if (ia >= geoset.vertices.size() || ib >= geoset.vertices.size() || ic >= geoset.vertices.size()) {
                continue;
            }

            const Vec3& a = geoset.vertices[ia];
            const Vec3& b = geoset.vertices[ib];
            const Vec3& c = geoset.vertices[ic];
            const Vec2& ua = geoset.uvs[ia];
            const Vec2& ub = geoset.uvs[ib];
            const Vec2& uc = geoset.uvs[ic];

            const auto edgeLength = [](const Vec3& p, const Vec3& q) {
                const double dx = p.x - q.x;
                const double dy = p.y - q.y;
                const double dz = p.z - q.z;
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            const double maxEdge = std::max({ edgeLength(a, b), edgeLength(b, c), edgeLength(c, a) });
            const int steps = std::clamp(static_cast<int>(std::ceil(maxEdge / 4.0)), 4, 256);

            for (int su = 0; su <= steps; ++su) {
                for (int sv = 0; sv <= steps - su; ++sv) {
                    const double w1 = static_cast<double>(su) / steps;
                    const double w2 = static_cast<double>(sv) / steps;
                    const double w0 = 1.0 - w1 - w2;

                    const double texU = ua.u * w0 + ub.u * w1 + uc.u * w2;
                    const double texV = ua.v * w0 + ub.v * w1 + uc.v * w2;

                    if (!AnyLayerVisible(images, texU, texV, threshold)) {
                        continue;
                    }

                    const double x = a.x * w0 + b.x * w1 + c.x * w2;
                    const double y = a.y * w0 + b.y * w1 + c.y * w2;
                    const double z = a.z * w0 + b.z * w1 + c.z * w2;
                    result.textured.AddPoint(x, y, z);
                    result.visual.AddPoint(x, y, z);
                    ++result.sampleCount;
                }
            }
        }
    }

    for (const ParticleEmitter2& emitter : model.particleEmitter2s) {
        if (!ParticleEmitter2CanEmit(emitter)) {
            continue;
        }

        const double radiusXY = EstimateParticleEmitter2RadiusXY(emitter);
        if (!std::isfinite(radiusXY) || radiusXY <= 0.0) {
            continue;
        }

        const double halfHeight = std::abs(FiniteOrZero(emitter.maxSegmentScaling)) * 0.5
            + std::abs(FiniteOrZero(emitter.gravity)) * std::max(0.0, FiniteOrZero(emitter.lifespan)) * std::max(0.0, FiniteOrZero(emitter.lifespan)) * 0.5;
        AddDiscXY(result.particles, emitter.pivot, radiusXY, halfHeight);
        AddDiscXY(result.visual, emitter.pivot, radiusXY, halfHeight);
        ++result.particleEmitter2EstimatedCount;
    }

    if (result.sampleCount == 0 && result.particleEmitter2EstimatedCount == 0) {
        result.warnings.push_back("No visible textured samples or active ParticleEmitter2 estimates were found; suggested range falls back to geometry radius.");
    }

    return result;
}

void PrintHelp() {
    std::cout
        << "Usage: mdx-range.exe <model.mdx> [--scale 1.0] [--json]\n"
        << "                     [--alpha-threshold 16] [--geometry-only]\n"
        << "                     [--texture-root <dir>]\n"
        << "\n"
        << "Reads Warcraft III MDX geometry. By default it also samples referenced BLP\n"
        << "textures and estimates PRE2 ParticleEmitter2 bounds to approximate visible\n"
        << "effect range more closely than a raw vertex radius.\n"
        << "\n"
        << "Options:\n"
        << "  --scale <number>          Apply a model scale to suggested ranges.\n"
        << "  --alpha-threshold <0-255> Visibility threshold. Default: 16.\n"
        << "  --geometry-only           Use the old GEOS/VRTX vertex radius only.\n"
        << "  --texture-root <dir>      Extra root used to resolve war3mapImported paths.\n"
        << "  --json                    Emit JSON instead of text.\n"
        << "  --help                    Show this help.\n";
}

struct ChosenRange {
    double radius = 0.0;
    bool visual = false;
};

ChosenRange ChooseRange(const Model& model, const VisualResult& visual, const Options& options) {
    if (!options.geometryOnly && visual.visual.pointCount > 0) {
        return { visual.visual.radiusXY, true };
    }
    return { model.geometry.radiusXY, false };
}

void PrintTextResult(const fs::path& path, const Model& model, const VisualResult& visual, const Options& options) {
    const ChosenRange chosen = ChooseRange(model, visual, options);
    const double scaledChosen = chosen.radius * options.scale;

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "file: " << PathToUtf8(path) << "\n";
    std::cout << "vertexCount: " << model.vertexCount << "\n";
    std::cout << "scale: " << options.scale << "\n";
    std::cout << "alphaThreshold: " << options.alphaThreshold << "\n";
    std::cout << "rangeMode: " << (chosen.visual ? "visual" : "geometry") << "\n";
    std::cout << "suggestedJassRange: " << static_cast<long long>(std::ceil(scaledChosen)) << "\n";

    if (!options.geometryOnly && visual.visual.pointCount > 0) {
        std::cout << "visualRadiusXY: " << visual.visual.radiusXY << "\n";
        std::cout << "scaledVisualRadiusXY: " << (visual.visual.radiusXY * options.scale) << "\n";
        std::cout << "visualDiameterX: " << (visual.visual.maxX - visual.visual.minX) << "\n";
        std::cout << "visualDiameterY: " << (visual.visual.maxY - visual.visual.minY) << "\n";
    } else {
        std::cout << "visualRadiusXY: unavailable\n";
    }

    std::cout << "particleEmitter2Count: " << model.particleEmitter2s.size() << "\n";
    std::cout << "particleEmitter2EstimatedCount: " << visual.particleEmitter2EstimatedCount << "\n";
    if (!options.geometryOnly && visual.particles.pointCount > 0) {
        std::cout << "particleRadiusXY: " << visual.particles.radiusXY << "\n";
        std::cout << "scaledParticleRadiusXY: " << (visual.particles.radiusXY * options.scale) << "\n";
    } else {
        std::cout << "particleRadiusXY: unavailable\n";
    }

    std::cout << "geometryRadiusXY: " << model.geometry.radiusXY << "\n";
    std::cout << "geometrySuggestedRange: " << static_cast<long long>(std::ceil(model.geometry.radiusXY * options.scale)) << "\n";
    std::cout << "geometryDiameterX: " << (model.geometry.maxX - model.geometry.minX) << "\n";
    std::cout << "geometryDiameterY: " << (model.geometry.maxY - model.geometry.minY) << "\n";
    std::cout << "heightZ: " << (model.geometry.maxZ - model.geometry.minZ) << "\n";
    std::cout << "sampleCount: " << visual.sampleCount << "\n";
    std::cout << "textureWarnings: " << visual.warnings.size() << "\n";
    for (const std::string& warning : visual.warnings) {
        std::cout << "warning: " << warning << "\n";
    }
}

void PrintJsonResult(const fs::path& path, const Model& model, const VisualResult& visual, const Options& options) {
    const ChosenRange chosen = ChooseRange(model, visual, options);
    const double scaledChosen = chosen.radius * options.scale;

    std::cout << std::fixed << std::setprecision(6);
    std::cout
        << "{\n"
        << "  \"file\": \"" << JsonEscape(PathToUtf8(path)) << "\",\n"
        << "  \"vertexCount\": " << model.vertexCount << ",\n"
        << "  \"scale\": " << options.scale << ",\n"
        << "  \"alphaThreshold\": " << options.alphaThreshold << ",\n"
        << "  \"rangeMode\": \"" << (chosen.visual ? "visual" : "geometry") << "\",\n"
        << "  \"suggestedJassRange\": " << static_cast<long long>(std::ceil(scaledChosen)) << ",\n";

    if (!options.geometryOnly && visual.visual.pointCount > 0) {
        std::cout
            << "  \"visualRadiusXY\": " << visual.visual.radiusXY << ",\n"
            << "  \"scaledVisualRadiusXY\": " << (visual.visual.radiusXY * options.scale) << ",\n"
            << "  \"visualDiameterX\": " << (visual.visual.maxX - visual.visual.minX) << ",\n"
            << "  \"visualDiameterY\": " << (visual.visual.maxY - visual.visual.minY) << ",\n";
    } else {
        std::cout
            << "  \"visualRadiusXY\": null,\n"
            << "  \"scaledVisualRadiusXY\": null,\n"
            << "  \"visualDiameterX\": null,\n"
            << "  \"visualDiameterY\": null,\n";
    }

    std::cout
        << "  \"particleEmitter2Count\": " << model.particleEmitter2s.size() << ",\n"
        << "  \"particleEmitter2EstimatedCount\": " << visual.particleEmitter2EstimatedCount << ",\n";
    if (!options.geometryOnly && visual.particles.pointCount > 0) {
        std::cout
            << "  \"particleRadiusXY\": " << visual.particles.radiusXY << ",\n"
            << "  \"scaledParticleRadiusXY\": " << (visual.particles.radiusXY * options.scale) << ",\n";
    } else {
        std::cout
            << "  \"particleRadiusXY\": null,\n"
            << "  \"scaledParticleRadiusXY\": null,\n";
    }

    std::cout
        << "  \"geometryRadiusXY\": " << model.geometry.radiusXY << ",\n"
        << "  \"geometrySuggestedRange\": " << static_cast<long long>(std::ceil(model.geometry.radiusXY * options.scale)) << ",\n"
        << "  \"geometryDiameterX\": " << (model.geometry.maxX - model.geometry.minX) << ",\n"
        << "  \"geometryDiameterY\": " << (model.geometry.maxY - model.geometry.minY) << ",\n"
        << "  \"heightZ\": " << (model.geometry.maxZ - model.geometry.minZ) << ",\n"
        << "  \"sampleCount\": " << visual.sampleCount << ",\n"
        << "  \"textureWarnings\": [";

    for (std::size_t i = 0; i < visual.warnings.size(); ++i) {
        if (i != 0) {
            std::cout << ", ";
        }
        std::cout << "\"" << JsonEscape(visual.warnings[i]) << "\"";
    }

    std::cout << "]\n}\n";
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

        if (arg == "--geometry-only") {
            options.geometryOnly = true;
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

        if (arg == "--alpha-threshold") {
            if (i + 1 >= argc) {
                throw std::runtime_error("--alpha-threshold requires a value from 0 to 255.");
            }

            options.alphaThreshold = std::stoi(std::basic_string<CharT>(argv[++i]));
            if (options.alphaThreshold < 0 || options.alphaThreshold > 255) {
                throw std::runtime_error("--alpha-threshold must be between 0 and 255.");
            }
            continue;
        }

        if (arg == "--texture-root") {
            if (i + 1 >= argc) {
                throw std::runtime_error("--texture-root requires a directory path.");
            }
            options.textureRoot = fs::path(std::basic_string<CharT>(argv[++i]));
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
        const Model model = ParseMDX(data);
        VisualResult visual;
        if (!options.geometryOnly) {
            visual = ComputeVisibleBounds(model, options);
        }

        if (options.json) {
            PrintJsonResult(options.inputPath, model, visual, options);
        } else {
            PrintTextResult(options.inputPath, model, visual, options);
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
