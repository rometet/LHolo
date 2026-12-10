// LHolo - Client-side projection renderer for Minecraft Bedrock Windows
// Copyright (C) 2026  MarmieQi
//
// Sync protocol compatibility negotiation (SYNC-02).
//
// The handshake must answer three questions before any placement is exchanged:
//
//   1. can these two peers talk at all (major version)?
//   2. which optional features may be used (feature intersection)?
//   3. what limits apply (the stricter of the two sides)?
//
// Getting any of these wrong is not a cosmetic bug: a client that assumes a
// feature the server does not implement will send an opcode the server rejects
// mid-transfer, and a client that assumes a larger file limit will start an
// upload that the server aborts after the bytes are already on the wire.
//
// This module is engine-free and exhaustively unit tested. It deliberately
// refuses rather than guesses:
//   * a major-version mismatch is refused, never "best effort";
//   * an unknown feature name is ignored, not treated as supported;
//   * a missing limit falls back to the protocol default, never to "unlimited";
//   * a peer that claims a limit above the protocol ceiling is clamped, so a
//     malicious or buggy peer cannot widen the local limits.

#pragma once

#include "sync/common/Protocol.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lholo::sync {

// Feature names exchanged in HELLO / HELLO_ACK. Kept as constants so a typo in
// one side cannot silently disable a feature.
inline constexpr char const* kFeatureFiles = "files";
inline constexpr char const* kFeaturePlacements = "placements";
inline constexpr char const* kFeatureEditLock = "edit_lock";
// SYNC-02 additions. A peer that does not advertise these simply does not get
// the behaviour; nothing degrades silently.
inline constexpr char const* kFeatureResume = "resume";
inline constexpr char const* kFeatureCatalogDelta = "catalog_delta";
inline constexpr char const* kFeatureSubregion = "subregion";

enum class HandshakeVerdict : std::uint8_t {
    Compatible = 0,
    // The peer speaks a different major version. Refused: the frame layout and
    // opcode meanings are not guaranteed to match.
    MajorMismatch,
    // The peer speaks a newer minor version. Accepted, but only the features
    // both sides advertise are used.
    CompatibleOlderPeer,
    // The peer did not advertise a feature this build requires to function.
    MissingRequiredFeature,
};

[[nodiscard]] constexpr char const* handshakeVerdictName(HandshakeVerdict verdict) noexcept {
    switch (verdict) {
    case HandshakeVerdict::Compatible:            return "compatible";
    case HandshakeVerdict::MajorMismatch:         return "major-mismatch";
    case HandshakeVerdict::CompatibleOlderPeer:   return "compatible-older-peer";
    case HandshakeVerdict::MissingRequiredFeature:return "missing-required-feature";
    }
    return "unknown";
}

// The negotiated session parameters. Every field is the stricter of the two
// sides, so neither peer can be surprised by a limit it did not agree to.
struct NegotiatedSession {
    HandshakeVerdict verdict{HandshakeVerdict::MajorMismatch};
    std::uint16_t    protocolMajor{kProtocolMajor};
    std::uint16_t    protocolMinor{kProtocolMinor};
    // Features both sides advertised, in the local order.
    std::vector<std::string> features;
    std::uint64_t    maxFileBytes{kDefaultMaxFileBytes};
    std::uint32_t    maxActiveTransfers{2};
    std::uint32_t    chunkBytes{kDefaultChunkBytes};
    std::uint32_t    window{kDefaultWindow};
    // True when the peer advertised a newer minor version than this build.
    bool             peerIsNewer{};

    [[nodiscard]] bool compatible() const noexcept {
        return verdict == HandshakeVerdict::Compatible
            || verdict == HandshakeVerdict::CompatibleOlderPeer;
    }
    [[nodiscard]] bool has(std::string_view feature) const {
        return std::find(features.begin(), features.end(), feature) != features.end();
    }
};

// What the local side advertises and requires.
struct LocalCapabilities {
    std::uint16_t protocolMajor{kProtocolMajor};
    std::uint16_t protocolMinor{kProtocolMinor};
    std::vector<std::string> features{
        kFeatureFiles, kFeaturePlacements, kFeatureEditLock,
        kFeatureResume, kFeatureCatalogDelta};
    // Features without which this build cannot operate at all. A peer missing
    // one of these is refused instead of degraded.
    std::vector<std::string> required{kFeatureFiles, kFeaturePlacements};
    std::uint64_t maxFileBytes{kDefaultMaxFileBytes};
    std::uint32_t maxActiveTransfers{2};
    std::uint32_t chunkBytes{kDefaultChunkBytes};
    std::uint32_t window{kDefaultWindow};
};

// What the peer claimed in its HELLO / HELLO_ACK.
struct PeerCapabilities {
    std::uint16_t protocolMajor{kProtocolMajor};
    std::uint16_t protocolMinor{kProtocolMinor};
    std::vector<std::string> features;
    // Absent means "the peer did not say", which falls back to the protocol
    // default rather than to unlimited.
    std::optional<std::uint64_t> maxFileBytes;
    std::optional<std::uint32_t> maxActiveTransfers;
    std::optional<std::uint32_t> chunkBytes;
    std::optional<std::uint32_t> window;
};

// Clamps a peer-claimed value into [minimum, ceiling]. A peer cannot widen the
// local limit, and a zero/absent value falls back to the default.
[[nodiscard]] inline std::uint64_t clampPeerLimit(
    std::optional<std::uint64_t> claimed,
    std::uint64_t                fallback,
    std::uint64_t                ceiling
) noexcept {
    if (!claimed || *claimed == 0) return std::min(fallback, ceiling);
    return std::min(*claimed, ceiling);
}

// The single negotiation entry point.
[[nodiscard]] inline NegotiatedSession negotiate(
    LocalCapabilities const& local,
    PeerCapabilities const&  peer
) {
    NegotiatedSession session;
    session.protocolMajor = local.protocolMajor;
    session.protocolMinor = local.protocolMinor;

    // A different major version is refused outright. There is no safe
    // "best effort" here: the frame header and opcode meanings may differ.
    if (peer.protocolMajor != local.protocolMajor) {
        session.verdict = HandshakeVerdict::MajorMismatch;
        return session;
    }
    session.peerIsNewer = peer.protocolMinor > local.protocolMinor;

    // Feature intersection, in the local order. An unknown peer feature is
    // simply not in the local list, so it is ignored rather than trusted.
    for (auto const& feature : local.features) {
        if (std::find(peer.features.begin(), peer.features.end(), feature) != peer.features.end())
            session.features.push_back(feature);
    }
    // Every locally required feature must survive the intersection.
    for (auto const& required : local.required) {
        if (std::find(session.features.begin(), session.features.end(), required) == session.features.end()) {
            session.verdict = HandshakeVerdict::MissingRequiredFeature;
            return session;
        }
    }

    // Limits: the stricter of the two, clamped to the protocol ceiling.
    session.maxFileBytes = std::min(
        local.maxFileBytes,
        clampPeerLimit(peer.maxFileBytes, kDefaultMaxFileBytes, kAbsoluteMaxFileBytes));
    session.maxActiveTransfers = std::min(
        local.maxActiveTransfers,
        static_cast<std::uint32_t>(clampPeerLimit(peer.maxActiveTransfers, 2, 8)));
    session.chunkBytes = std::min(
        local.chunkBytes,
        static_cast<std::uint32_t>(clampPeerLimit(peer.chunkBytes, kDefaultChunkBytes, kMaxFileChunkBytes)));
    session.window = std::min(
        local.window,
        static_cast<std::uint32_t>(clampPeerLimit(peer.window, kDefaultWindow, 64)));
    // A zero chunk size would stall a transfer, so it is floored at 1.
    if (session.chunkBytes == 0) session.chunkBytes = 1;
    if (session.window == 0) session.window = 1;

    session.verdict = session.peerIsNewer
        ? HandshakeVerdict::CompatibleOlderPeer
        : HandshakeVerdict::Compatible;
    return session;
}

// A human-readable compatibility row for the documented matrix. The handoff
// requires the matrix to record old x old, current x current, current x old,
// old x current and vanilla x current; this helper produces one row so the
// documentation and the tests cannot drift apart.
struct CompatibilityRow {
    std::string     clientLabel;
    std::string     serverLabel;
    HandshakeVerdict verdict{HandshakeVerdict::MajorMismatch};
    bool            canExchangeFiles{};
    bool            canExchangePlacements{};
    bool            canUseEditLock{};
    bool            canResume{};
};

[[nodiscard]] inline CompatibilityRow describeCompatibility(
    std::string_view clientLabel,
    std::string_view serverLabel,
    NegotiatedSession const& session
) {
    CompatibilityRow row;
    row.clientLabel = std::string{clientLabel};
    row.serverLabel = std::string{serverLabel};
    row.verdict = session.verdict;
    row.canExchangeFiles = session.compatible() && session.has(kFeatureFiles);
    row.canExchangePlacements = session.compatible() && session.has(kFeaturePlacements);
    row.canUseEditLock = session.compatible() && session.has(kFeatureEditLock);
    row.canResume = session.compatible() && session.has(kFeatureResume);
    return row;
}

} // namespace lholo::sync
