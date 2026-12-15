#pragma once
#include "ui/BlockIconStore.h"
#include <array>
#include <cmath>
#include <algorithm>
#include <string_view>

namespace lholo::ui::icons {
// Inventory-style thumbnails are generated from the active pack's real
// textures. Only known solid shapes are rendered as geometry: arbitrary
// models, vegetation and transparent geometry retain the original flat image.
enum class IconShape { Flat, Cube, Slab, Stairs };
inline IconShape iconShape(std::string_view name) {
    if(!name.starts_with("minecraft:"))return IconShape::Flat;
    name.remove_prefix(10);
    if(name.ends_with("_stairs"))return IconShape::Stairs;
    if(name.ends_with("_slab") || name=="stone_slab" || name=="wooden_slab"){
        return name.find("double")!=name.npos?IconShape::Cube:IconShape::Slab;
    }
    if(name.ends_with("_terracotta") || name=="hardened_clay" || name=="terracotta" ||
       name.ends_with("_planks") || name.ends_with("_log") || name.ends_with("_wood") ||
       name.ends_with("_concrete") || name.ends_with("_concrete_powder") ||
       name.ends_with("_wool") || name.ends_with("_ore") ||
       name.ends_with("_bricks") || name.ends_with("_piston") ||
       name=="brick_block" || name=="stone" || name=="granite" || name=="diorite" ||
       name=="andesite" || name=="cobblestone" || name=="mossy_cobblestone" ||
       name=="grass_block" || name=="dirt" || name=="sand" || name=="gravel" ||
       name=="deepslate" || name=="tuff" || name=="basalt" || name=="polished_basalt" ||
       name=="obsidian" || name=="crying_obsidian" || name=="redstone_block" ||
       name=="iron_block" || name=="gold_block" || name=="diamond_block" ||
       name=="emerald_block" || name=="coal_block" || name=="quartz_block" ||
       name=="shroomlight" || name=="piston" || name=="observer" ||
       name=="furnace" || name=="dispenser" || name=="dropper" || name=="moss_block" ||
       name=="copper_block" || name=="waxed_copper" || name=="exposed_copper" ||
       name=="weathered_copper" || name=="oxidized_copper" ||
       name=="waxed_exposed_copper" || name=="waxed_weathered_copper" || name=="waxed_oxidized_copper" ||
       name.ends_with("_cut_copper") || name.ends_with("_chiseled_copper"))
        return IconShape::Cube;
    return IconShape::Flat;
}
inline bool opaqueIconFace(Pixels const& image) {
    if(!image.width || !image.height || image.rgba.size()!=std::size_t(image.width)*image.height*4)return false;
    for(std::size_t i=3;i<image.rgba.size();i+=4)if(image.rgba[i]!=255)return false;
    return true;
}
inline std::shared_ptr<Pixels const> renderInventoryBlock(IconShape shape,Pixels const& top,Pixels const& left,Pixels const& right) {
    if(shape==IconShape::Flat || !opaqueIconFace(top) || !opaqueIconFace(left) || !opaqueIconFace(right))return {};
    struct Box {std::array<float,3> low,high;};
    std::array<Box,2> boxes{{{{0,0,0},{1,1,1}},{{0,.5f,0},{1,1,.5f}}}};
    unsigned count=1;
    if(shape==IconShape::Slab || shape==IconShape::Stairs)boxes[0].high[1]=.5f;
    if(shape==IconShape::Stairs)count=2;
    constexpr unsigned size=64;
    auto out=std::make_shared<Pixels>();
    out->width=out->height=size;out->rgba.assign(size*size*4,0);
    // Orthographic camera at (+x,+y,+z), with equal world-space axes.
    // Find the closest exit face of each solid cuboid for every pixel.
    for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x){
        float u=(x+.5f-size*.5f)/28.f;
        float v=(y+.5f-size*.5f)/14.f;
        if(shape==IconShape::Slab)v+=.5f; // vertically center the half block
        std::array<float,3> p{(v+u)*.5f,0,(v-u)*.5f};
        float best=-100.f;int face=-1;
        for(unsigned b=0;b<count;++b){
            float enter=-100.f,exit=100.f;int exitFace=0;
            for(int axis=0;axis<3;++axis){
                enter=std::max(enter,boxes[b].low[axis]-p[axis]);
                auto end=boxes[b].high[axis]-p[axis];
                if(end<exit){exit=end;exitFace=axis;}
            }
            if(enter<=exit && exit>best){best=exit;face=exitFace;}
        }
        if(face<0)continue;
        for(auto& value:p)value+=best;
        auto const* image=face==1?&top:face==2?&left:&right;
        float tx=face==0?p[2]:p[0],ty=face==1?p[2]:1.f-p[1];
        auto ix=std::min(image->width-1,static_cast<unsigned>(std::clamp(tx,0.f,1.f)*image->width));
        auto iy=std::min(image->height-1,static_cast<unsigned>(std::clamp(ty,0.f,1.f)*image->height));
        auto src=(std::size_t(iy)*image->width+ix)*4,dst=(std::size_t(y)*size+x)*4;
        unsigned shade=face==1?100:face==2?81:64;
        for(unsigned c=0;c<3;++c)out->rgba[dst+c]=static_cast<std::uint8_t>(image->rgba[src+c]*shade/100);
        out->rgba[dst+3]=255;
    }
    return out;
}
}
