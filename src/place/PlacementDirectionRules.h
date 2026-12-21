// LHolo - targeted assisted-placement direction policy
#pragma once

#include <string_view>
#include <optional>
#include <cstdint>

namespace lholo::place::detail {

// Face pairs down/up, north/south, west/east correspond to Y, Z, X.
// A log needs an axis; a rod needs a direction including its sign.
struct SupportOrientation {
    enum Kind { Free, Axis, Rod } kind{Free};
    int value{-1};
    bool operator==(SupportOrientation const&) const = default;

    bool accepts(int face, bool adjacent, SupportOrientation support) const {
        if(kind==Free) return true;
        if(!adjacent || face<0 || face>=6 || value<0) return false;
        if(kind==Axis) return value==face/2;
        // A rod placed on the tip of another rod reverses direction.
        if(support.kind==Rod && support.value<0) return false;
        return value==((support.kind==Rod && support.value==face) ? (face^1) : face);
    }
};

template<class BlockT,class Read>
SupportOrientation supportOrientation(BlockT const& b,Read read) {
    auto const& name=b.getTypeName();
    if(name=="minecraft:end_rod") {
        auto facing=read(b,"facing_direction");
        if(facing.empty()) facing=read(b,"minecraft:facing_direction");
        constexpr std::string_view names[]{"down","up","north","south","west","east"};
        for(int i=0;i<6;++i)
            if(facing==names[i] || (facing.size()==1 && facing[0]=='0'+i))
                return {SupportOrientation::Rod,i};
        return {SupportOrientation::Rod,-1};
    }
    if(name.starts_with("minecraft:") && (name.ends_with("_log") || name=="minecraft:log" || name=="minecraft:log2")) {
        auto const axis=read(b,"pillar_axis");
        return {SupportOrientation::Axis,axis=="y"?0:axis=="z"?1:axis=="x"?2:-1};
    }
    return {};
}

// Plain/colored terracotta has no facing. Glazed terracotta does, and its
// Bedrock facing_direction is established by the placing player's yaw.
inline constexpr bool isGlazedTerracotta(std::string_view name) noexcept {
    return name.starts_with("minecraft:") &&
        (name == "minecraft:glazed_terracotta" ||
         name.ends_with("_glazed_terracotta"));
}

enum class PlacementDirectionRule {
    None,
    Facing,
    Horizontal,
    Orientation,
    Lever,
    Bell,
    Trapdoor,
};

inline constexpr PlacementDirectionRule placementDirectionRule(std::string_view name) {
    if (isGlazedTerracotta(name)
        || name == "minecraft:hopper"
        || name == "minecraft:ladder"
        || name == "minecraft:observer"
        || name == "minecraft:dispenser"
        || name == "minecraft:dropper"
        || name == "minecraft:piston"
        || name == "minecraft:sticky_piston"
        || name == "minecraft:barrel"
        || name.ends_with("lightning_rod")
        || name.ends_with("_button")) {
        return PlacementDirectionRule::Facing;
    }
    if (name == "minecraft:unpowered_repeater"
        || name == "minecraft:powered_repeater"
        || name == "minecraft:unpowered_comparator"
        || name == "minecraft:powered_comparator"
        || name == "minecraft:tripwire_hook"
        || name == "minecraft:lectern"
        || name == "minecraft:calibrated_sculk_sensor"
        || name == "minecraft:chiseled_bookshelf"
        || name == "minecraft:fence_gate"
        || name.ends_with("_fence_gate")
        || name.ends_with("_shelf")) {
        return PlacementDirectionRule::Horizontal;
    }
    if (name == "minecraft:crafter") return PlacementDirectionRule::Orientation;
    if (name == "minecraft:lever") return PlacementDirectionRule::Lever;
    if (name == "minecraft:bell") return PlacementDirectionRule::Bell;
    if (name == "minecraft:trapdoor" || name.ends_with("_trapdoor")) {
        return PlacementDirectionRule::Trapdoor;
    }
    return PlacementDirectionRule::None;
}

inline constexpr bool isTrapdoor(std::string_view name) noexcept {
    return name.starts_with("minecraft:") && (name=="minecraft:trapdoor" || name.ends_with("_trapdoor"));
}
inline constexpr bool suppressRepeatedTrapdoorUse(bool assisted,bool freshPress,bool owned,bool recent,std::string_view name) noexcept {
    return assisted && !freshPress && !owned && recent && isTrapdoor(name);
}
// Bedrock multiface bits use a different ordering than Facing::Name.
inline constexpr int glowLichenMask(std::string_view s) noexcept {
    if(s.empty() || s.size()>2)return -1;
    int n=0;
    for(char c:s) {if(c<'0'||c>'9')return -1;n=n*10+c-'0';}
    if(n>63)return -1;
    // The stored zero permutation renders all six faces.
    return n==0?63:n;
}
inline constexpr int glowLichenSupportBit(unsigned face) noexcept {
    constexpr int bits[]{1,2,16,4,8,32};
    return face<6?bits[face]:0;
}
inline constexpr bool glowLichenNeedsFace(int current,int expected) noexcept {
    return current>=0 && expected>0 && expected<=63
        && (current&~expected)==0 && current!=expected;
}
inline constexpr bool glowLichenNextFaceMatches(int current,int expected,int predicted,unsigned supportFace) noexcept {
    int const bit=glowLichenSupportBit(supportFace);
    return glowLichenNeedsFace(current,expected) && bit!=0
        && (expected&bit)!=0 && (current&bit)==0 && predicted==(current|bit);
}
inline constexpr bool isProtectedUtilityName(std::string_view name) noexcept {
    return name=="minecraft:firework_rocket" || name=="minecraft:fireworks"
        || name=="minecraft:elytra" || name=="minecraft:ender_pearl"
        || name=="minecraft:shield" || name=="minecraft:bow"
        || name=="minecraft:crossbow" || name=="minecraft:trident"
        || name=="minecraft:fishing_rod" || name=="minecraft:flint_and_steel"
        || name=="minecraft:shears" || name=="minecraft:totem_of_undying"
        || name=="minecraft:spyglass" || name=="minecraft:brush";
}
inline constexpr bool isEnvironmentOnlyPlacementBlock(std::string_view name) {
    return name == "minecraft:redstone_wire"
        || name == "minecraft:trip_wire"
        || name == "minecraft:tripwire"
        || name == "minecraft:daylight_detector"
        || name == "minecraft:daylight_detector_inverted"
        || name == "minecraft:sculk_sensor"
        || name.ends_with("copper_bulb")
        || name.ends_with("_pressure_plate");
}

// Pure serialized-state selection used by the native prediction path. Both
// accessors return an empty string for an absent/unsupported state.
template <class Predicted, class Expected>
bool placementDirectionStatesMatch(PlacementDirectionRule rule, Predicted predicted, Expected expected) {
    auto same = [&](char const* key) {
        auto const value = expected(key);
        return !value.empty() && predicted(key) == value;
    };
    auto first = [&](char const* primary, char const* fallback) {
        return !expected(primary).empty() ? same(primary) : same(fallback);
    };
    switch (rule) {
    case PlacementDirectionRule::Facing: return first("minecraft:facing_direction", "facing_direction");
    case PlacementDirectionRule::Horizontal: return first("minecraft:cardinal_direction", "direction");
    case PlacementDirectionRule::Orientation: return same("orientation");
    case PlacementDirectionRule::Lever: return same("lever_direction");
    case PlacementDirectionRule::Bell: return same("direction") && same("attachment");
    case PlacementDirectionRule::Trapdoor: return first("minecraft:cardinal_direction", "direction") && same("upside_down_bit");
    case PlacementDirectionRule::None: return false;
    }
    return false;
}

inline constexpr std::optional<std::uint8_t> deterministicSupportFace(
    std::string_view name, std::string_view facing, std::string_view torchFacing
) {
    // Ladder facing is outward from its supporting wall.
    if (name == "minecraft:ladder") {
        if (facing == "2" || facing == "north") return 3;
        if (facing == "3" || facing == "south") return 2;
        if (facing == "4" || facing == "west") return 5;
        if (facing == "5" || facing == "east") return 4;
        return std::nullopt;
    }
    if (name == "minecraft:hopper") {
        if (facing == "0" || facing == "down") return 0;
        if (facing == "2" || facing == "north") return 2;
        if (facing == "3" || facing == "south") return 3;
        if (facing == "4" || facing == "west") return 4;
        if (facing == "5" || facing == "east") return 5;
        return std::nullopt;
    }
    if (torchFacing == "top") return 0;
    if (torchFacing == "north") return 2;
    if (torchFacing == "south") return 3;
    if (torchFacing == "west") return 4;
    if (torchFacing == "east") return 5;
    return std::nullopt;
}
inline constexpr bool isPlacementControlledStateKey(std::string_view key) {
    return key == "direction"
        || key == "minecraft:cardinal_direction"
        || key == "facing_direction"
        || key == "minecraft:facing_direction"
        || key == "orientation"
        || key == "pillar_axis"
        || key == "weirdo_direction"
        || key == "upside_down_bit"
        || key == "top_slot_bit"
        || key == "minecraft:vertical_half"
        || key == "torch_facing_direction"
        || key == "ground_sign_direction"
        || key == "rail_direction"
        || key == "lever_direction"
        || key == "attachment"
        || key == "minecraft:block_face"
        || key == "vertical_direction"
        || key == "upper_block_bit"
        || key == "head_piece_bit";
}

} // namespace lholo::place::detail
