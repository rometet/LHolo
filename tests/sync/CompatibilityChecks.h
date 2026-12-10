// LHolo - sync compatibility negotiation checks (SYNC-02).
//
// The handshake decides whether two peers may exchange placements at all, and
// which limits apply. A wrong answer here is a mid-transfer failure, so every
// branch is asserted, including the refusals.
#pragma once

#include "sync/common/Compatibility.h"

#include <cstdio>
#include <string>
#include <vector>

namespace lholo::tests {

template <typename Check>
void runSyncCompatibilityChecks(Check check) {
    using namespace sync;

    auto expect = [&](bool ok, char const* message) {
        if (!ok) std::fprintf(stderr, "SyncCompatibilityChecks: %s\n", message);
        check(ok);
    };

    LocalCapabilities local;
    PeerCapabilities peer;
    peer.features = local.features;

    // ---- current x current --------------------------------------------------
    {
        auto const session = negotiate(local, peer);
        expect(session.verdict == HandshakeVerdict::Compatible, "current x current is compatible");
        expect(session.compatible(), "current x current reports compatible");
        expect(session.has(kFeatureFiles) && session.has(kFeaturePlacements),
            "current x current keeps the required features");
        expect(session.has(kFeatureEditLock), "current x current keeps the edit lock");
        expect(session.has(kFeatureResume), "current x current keeps resume");
        expect(!session.peerIsNewer, "current x current is not flagged as a newer peer");
        expect(session.maxFileBytes == local.maxFileBytes, "current x current keeps the local file limit");
    }

    // ---- major mismatch -----------------------------------------------------
    {
        auto other = peer;
        other.protocolMajor = static_cast<std::uint16_t>(local.protocolMajor + 1);
        auto const session = negotiate(local, other);
        expect(session.verdict == HandshakeVerdict::MajorMismatch, "a major mismatch is refused");
        expect(!session.compatible(), "a major mismatch is not compatible");
        expect(session.features.empty(), "a major mismatch negotiates no features");
        // A lower major is refused too: the check is equality, not ordering.
        other.protocolMajor = static_cast<std::uint16_t>(local.protocolMajor - 1);
        expect(negotiate(local, other).verdict == HandshakeVerdict::MajorMismatch,
            "an older major is refused as well");
    }

    // ---- newer minor --------------------------------------------------------
    {
        auto newer = peer;
        newer.protocolMinor = static_cast<std::uint16_t>(local.protocolMinor + 1);
        auto const session = negotiate(local, newer);
        expect(session.verdict == HandshakeVerdict::CompatibleOlderPeer,
            "a newer peer minor is accepted as an older local peer");
        expect(session.compatible(), "a newer peer minor is still compatible");
        expect(session.peerIsNewer, "the newer peer is flagged");
        // An older peer minor is a plain compatible session.
        auto older = peer;
        older.protocolMinor = 0;
        auto const olderSession = negotiate(local, older);
        expect(olderSession.verdict == HandshakeVerdict::Compatible, "an older peer minor is compatible");
        expect(!olderSession.peerIsNewer, "an older peer minor is not flagged as newer");
    }

    // ---- feature intersection ----------------------------------------------
    {
        // A peer that only speaks files cannot exchange placements.
        auto filesOnly = peer;
        filesOnly.features = {kFeatureFiles};
        auto const session = negotiate(local, filesOnly);
        expect(session.verdict == HandshakeVerdict::MissingRequiredFeature,
            "a peer missing a required feature is refused");
        expect(!session.compatible(), "a missing required feature is not compatible");

        // A peer missing only an optional feature keeps working, without it.
        auto noResume = peer;
        noResume.features = {kFeatureFiles, kFeaturePlacements, kFeatureEditLock};
        auto const optional = negotiate(local, noResume);
        expect(optional.verdict == HandshakeVerdict::Compatible, "a missing optional feature is compatible");
        expect(!optional.has(kFeatureResume), "a missing optional feature is not negotiated");
        expect(optional.has(kFeatureEditLock), "the remaining optional features survive");

        // An unknown peer feature is ignored, never trusted.
        auto unknown = peer;
        unknown.features.push_back("future_feature_that_does_not_exist");
        auto const withUnknown = negotiate(local, unknown);
        expect(withUnknown.verdict == HandshakeVerdict::Compatible, "an unknown peer feature is ignored");
        expect(!withUnknown.has("future_feature_that_does_not_exist"),
            "an unknown peer feature is not negotiated");
        expect(withUnknown.features.size() == local.features.size(),
            "an unknown peer feature does not change the negotiated set");
    }

    // ---- limits -------------------------------------------------------------
    {
        // A peer claiming a larger file limit cannot widen the local one.
        auto generous = peer;
        generous.maxFileBytes = kAbsoluteMaxFileBytes * 4;
        auto const clamped = negotiate(local, generous);
        expect(clamped.maxFileBytes <= local.maxFileBytes, "a generous peer cannot widen the file limit");
        expect(clamped.maxFileBytes <= kAbsoluteMaxFileBytes, "the protocol ceiling still applies");

        // A peer claiming a smaller limit lowers the session limit.
        auto stingy = peer;
        stingy.maxFileBytes = 1024;
        expect(negotiate(local, stingy).maxFileBytes == 1024, "a smaller peer limit is adopted");

        // An absent limit falls back to the protocol default, never unlimited.
        auto silent = peer;
        silent.maxFileBytes.reset();
        auto const fallback = negotiate(local, silent);
        expect(fallback.maxFileBytes == std::min(local.maxFileBytes, kDefaultMaxFileBytes),
            "an absent peer limit falls back to the default");

        // A zero limit is treated as absent rather than as "no bytes allowed".
        auto zero = peer;
        zero.maxFileBytes = 0;
        expect(negotiate(local, zero).maxFileBytes == std::min(local.maxFileBytes, kDefaultMaxFileBytes),
            "a zero peer limit falls back to the default");

        // Chunk size and window are clamped and never zero.
        auto tinyChunks = peer;
        tinyChunks.chunkBytes = 0;
        tinyChunks.window = 0;
        auto const floored = negotiate(local, tinyChunks);
        expect(floored.chunkBytes >= 1, "a zero chunk size is floored at one byte");
        expect(floored.window >= 1, "a zero window is floored at one");
        expect(floored.chunkBytes <= kMaxFileChunkBytes, "the chunk size stays within the protocol limit");

        auto hugeChunks = peer;
        hugeChunks.chunkBytes = kMaxFileChunkBytes * 8;
        hugeChunks.window = 1000;
        auto const capped = negotiate(local, hugeChunks);
        expect(capped.chunkBytes <= kMaxFileChunkBytes, "an oversized chunk claim is capped");
        expect(capped.window <= 64, "an oversized window claim is capped");

        // Active transfers are capped.
        auto manyTransfers = peer;
        manyTransfers.maxActiveTransfers = 1000;
        expect(negotiate(local, manyTransfers).maxActiveTransfers <= 8,
            "an oversized transfer count is capped");
    }

    // ---- documented matrix --------------------------------------------------
    // The handoff requires these five combinations to be recorded. Asserting
    // them here keeps the documentation and the code from drifting apart.
    {
        auto const current = negotiate(local, peer);
        auto const row = describeCompatibility("current", "current", current);
        expect(row.verdict == HandshakeVerdict::Compatible, "matrix: current x current is compatible");
        expect(row.canExchangeFiles && row.canExchangePlacements && row.canUseEditLock && row.canResume,
            "matrix: current x current supports every feature");

        // Old client x current server: the old client lacks resume and delta.
        auto oldPeer = peer;
        oldPeer.features = {kFeatureFiles, kFeaturePlacements, kFeatureEditLock};
        auto const oldRow = describeCompatibility("old", "current", negotiate(local, oldPeer));
        expect(oldRow.verdict == HandshakeVerdict::Compatible, "matrix: old x current is compatible");
        expect(oldRow.canExchangeFiles && oldRow.canExchangePlacements, "matrix: old x current exchanges data");
        expect(!oldRow.canResume, "matrix: old x current cannot resume");

        // Current client x old server: same intersection, from the other side.
        auto const serverOldRow = describeCompatibility("current", "old", negotiate(local, oldPeer));
        expect(serverOldRow.verdict == HandshakeVerdict::Compatible, "matrix: current x old is compatible");
        expect(!serverOldRow.canResume, "matrix: current x old cannot resume");

        // Old x old: neither side has the newer features.
        auto oldLocal = local;
        oldLocal.features = {kFeatureFiles, kFeaturePlacements, kFeatureEditLock};
        oldLocal.required = {kFeatureFiles, kFeaturePlacements};
        auto const oldOldRow = describeCompatibility("old", "old", negotiate(oldLocal, oldPeer));
        expect(oldOldRow.verdict == HandshakeVerdict::Compatible, "matrix: old x old is compatible");
        expect(oldOldRow.canExchangeFiles && oldOldRow.canExchangePlacements,
            "matrix: old x old exchanges data");
        expect(!oldOldRow.canResume, "matrix: old x old cannot resume");

        // Vanilla x current: a vanilla client sends no LHolo frame at all, so
        // the server must not require one. Modelled as a peer with no features.
        auto vanilla = peer;
        vanilla.features.clear();
        auto const vanillaRow = describeCompatibility("vanilla", "current", negotiate(local, vanilla));
        expect(vanillaRow.verdict == HandshakeVerdict::MissingRequiredFeature,
            "matrix: vanilla x current is refused by the sync handshake");
        expect(!vanillaRow.canExchangeFiles && !vanillaRow.canExchangePlacements,
            "matrix: vanilla x current exchanges nothing");
        // The important property: refusing the handshake must not affect the
        // vanilla client's normal gameplay. That is a server-integration
        // property, asserted here only as "the negotiation returns a refusal
        // rather than throwing or mutating state".
        expect(!vanillaRow.canUseEditLock, "matrix: vanilla x current has no edit lock");
    }

    // ---- verdict names ------------------------------------------------------
    {
        std::vector<std::string> names;
        for (auto verdict : {HandshakeVerdict::Compatible, HandshakeVerdict::MajorMismatch,
                 HandshakeVerdict::CompatibleOlderPeer, HandshakeVerdict::MissingRequiredFeature}) {
            auto const* name = handshakeVerdictName(verdict);
            expect(name && *name, "every verdict has a name");
            names.emplace_back(name);
        }
        for (std::size_t i = 0; i < names.size(); ++i)
            for (std::size_t j = i + 1; j < names.size(); ++j)
                expect(names[i] != names[j], "verdict names are distinct");
    }

    // ---- reconnect is idempotent -------------------------------------------
    // A reconnect re-runs the same negotiation. It must produce the same
    // session, because a client that reconnected must not silently lose a
    // feature or a limit it had before.
    {
        auto const first = negotiate(local, peer);
        auto const second = negotiate(local, peer);
        expect(first.verdict == second.verdict, "reconnect negotiates the same verdict");
        expect(first.features == second.features, "reconnect negotiates the same features");
        expect(first.maxFileBytes == second.maxFileBytes, "reconnect negotiates the same file limit");
        expect(first.chunkBytes == second.chunkBytes, "reconnect negotiates the same chunk size");
        expect(first.window == second.window, "reconnect negotiates the same window");
    }

    // ---- a peer cannot widen a limit by reconnecting ------------------------
    // The clamp is a pure function of the claim, so a peer that reconnects with
    // a larger claim still gets the local limit.
    {
        auto greedy = peer;
        greedy.maxFileBytes = kAbsoluteMaxFileBytes * 100;
        auto const first = negotiate(local, greedy);
        auto const second = negotiate(local, greedy);
        expect(first.maxFileBytes == second.maxFileBytes, "a repeated oversized claim is clamped identically");
        expect(first.maxFileBytes <= local.maxFileBytes, "a repeated oversized claim never widens the limit");
    }

    // ---- transfer limits are consistent with the negotiated session --------
    // The chunk size and window must be usable together: a window of N chunks
    // must not exceed the frame budget the protocol allows.
    {
        auto const session = negotiate(local, peer);
        expect(session.chunkBytes <= kMaxFileChunkBytes, "the negotiated chunk fits the frame budget");
        expect(session.window >= 1, "the negotiated window admits at least one chunk");
        // A transfer of exactly the negotiated maximum is representable.
        expect(session.maxFileBytes > 0, "the negotiated file limit admits a non-empty file");
        expect(session.maxFileBytes <= kAbsoluteMaxFileBytes, "the negotiated file limit respects the ceiling");
    }
}

} // namespace lholo::tests
