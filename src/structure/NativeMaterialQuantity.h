#pragma once
#include "block/BlockStateRead.h"
#include "mc/deps/nbt/StringTag.h"
#include "block/BlockPlacementRules.h"
#include "structure/MaterialBucketConverter.h"
#include <algorithm>
#include <string_view>
namespace lholo::structure {
inline bool materialFluid(std::string_view n) {
    return n=="minecraft:water" || n=="minecraft:flowing_water" || n=="minecraft:lava" || n=="minecraft:flowing_lava";
}
inline bool materialFluidSource(Block const& b) {
    return materialFluid(b.getTypeName()) && block::serializedIntState(b,"liquid_depth").value_or(0)==0;
}
inline int nativeMaterialDirection(Block const& b) {
    if(auto d=block::serializedIntState(b,"direction");d && *d>=0 && *d<4)return *d;
    auto const* states=block::serializedBlockStates(b);
    if(states)for(auto key:{"minecraft:cardinal_direction","cardinal_direction"}){
        if(!states->contains(key) || states->at(key).getId()!=Tag::String)continue;
        auto const& value=static_cast<std::string const&>(states->at(key).get<StringTag>());
        if(value=="south")return 0;if(value=="west")return 1;if(value=="north")return 2;if(value=="east")return 3;
    }
    return -1;
}
inline bool materialSlab(std::string_view n) { return n.find("slab")!=n.npos; }
inline bool materialDoubleSlab(std::string_view n) { return materialSlab(n) && n.find("double")!=n.npos; }
inline unsigned nativeMaterialQuantity(Block const& b) {
    auto const n=b.getTypeName();
    auto v=[&](char const* key){return block::serializedIntState(b,key).value_or(0);};
    if (materialFluid(n)) return materialFluidSource(b)?1:0;
    if (materialDoubleSlab(n)) return 2;
    if (n=="minecraft:snow_layer") return std::clamp(v("height")+1,1,8);
    if (n=="minecraft:turtle_egg") return std::clamp(v("turtle_egg_count")+1,1,4);
    if (n=="minecraft:sea_pickle") return std::clamp(v("cluster_count")+1,1,4);
    if (n.ends_with("candle") && !n.ends_with("candle_cake")) return std::clamp(v("candles")+1,1,4);
    return 1;
}
inline std::string slabFamily(std::string_view n) {
    if (n.starts_with("minecraft:")) return block::slabItemName(n);
    std::string result{n}; auto at=result.find("double_");
    if(at!=result.npos)result.erase(at,7);
    return result;
}
inline bool sameMaterialVariant(Block const& expected,Block const& actual) {
    if(&expected==&actual)return true;
    auto const* a=block::serializedBlockStates(expected);
    auto const* b=block::serializedBlockStates(actual);
    if(!a)return true;
    for(auto const& [key,value]:*a){
        if(key!="color" && key!="stone_type" && key!="wood_type" && key!="old_log_type"
            && key!="new_log_type" && key!="sand_type" && key!="dirt_type" && key!="coral_color"
            && key!="stone_slab_type" && key!="stone_slab_type_2" && key!="stone_slab_type_3"
            && key!="stone_slab_type_4" && key!="prismarine_block_type" && key!="sand_stone_type"
            && key!="stone_brick_type" && key!="sponge_type" && key!="monster_egg_stone_type")continue;
        if(!b || !b->contains(key))return false;
        if(value.getId()==Tag::String){
            auto const& other=b->at(key);
            if(other.getId()!=Tag::String || static_cast<std::string const&>(value.get<StringTag>())!=
                static_cast<std::string const&>(other.get<StringTag>()))return false;
        }else if(block::serializedIntState(expected,key)!=block::serializedIntState(actual,key))return false;
    }
    return true;
}
inline bool sameSlabMaterial(Block const& expected,Block const& actual) {
    if(!materialSlab(expected.getTypeName()) || !materialSlab(actual.getTypeName()) ||
        slabFamily(expected.getTypeName())!=slabFamily(actual.getTypeName())) return false;
    for(auto key:{"stone_slab_type","stone_slab_type_2","stone_slab_type_3","stone_slab_type_4","wood_type"})
        if(block::serializedIntState(expected,key)!=block::serializedIntState(actual,key)) return false;
    // Legacy variant states can be strings. Compare their serialized tag values
    // when present; top/bottom orientation does not alter material identity.
    auto const* a=block::serializedBlockStates(expected);
    auto const* b=block::serializedBlockStates(actual);
    for(auto key:{"stone_slab_type","stone_slab_type_2","stone_slab_type_3","stone_slab_type_4","wood_type"}) {
        bool const ha=a && a->contains(key), hb=b && b->contains(key);
        if(ha!=hb)return false;
        if(ha && a->at(key).getId()==Tag::String &&
           (b->at(key).getId()!=Tag::String ||
            static_cast<std::string const&>(a->at(key).get<StringTag>())!=static_cast<std::string const&>(b->at(key).get<StringTag>())))return false;
    }
    return true;
}
inline unsigned observedBodyMaterial(Block const* expected,Block const& actual,bool sameType) {
    if(!expected || actual.isAir())return 0;
    auto const n=expected->getTypeName();
    if(materialFluid(n))return materialFluidSource(actual) && block::materialKey(n)==block::materialKey(actual.getTypeName()) ? 1u:0u;
    if(materialSlab(n))return sameSlabMaterial(*expected,actual)?nativeMaterialQuantity(actual):0u;
    if(!sameType || !sameMaterialVariant(*expected,actual))return 0;
    return nativeMaterialQuantity(actual);
}
}
