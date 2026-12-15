#pragma once
#include "ui/BlockIconStore.h"
#include "nlohmann/json.hpp"

namespace lholo::ui::icons {
struct MetadataLayer {std::string blocks,terrain;};
inline bool safeTexturePath(std::string_view value) {
    return value.starts_with("textures/") && value.size()<512 && value.find("..")==value.npos
        && value.find('\\')==value.npos && value.find(':')==value.npos && value.find('\0')==value.npos;
}
class Catalog {
    nlohmann::json blocks,terrain,items;
    std::string layerOrder{"single"};
    static nlohmann::json parse(std::string const& text) {
        if(text.size()>8*1024*1024)return {};
        return nlohmann::json::parse(text,nullptr,false,true);
    }
    static std::string texturePath(nlohmann::json const& atlas,std::string const& key,int frame) {
        if(!atlas.is_object() || !atlas.contains("texture_data"))return {};
        auto const& data=atlas["texture_data"];
        if(!data.is_object() || !data.contains(key) || !data[key].is_object() || !data[key].contains("textures"))return {};
        auto const* texture=&data[key]["textures"];
        if(texture->is_array()) {
            if(frame<0 || static_cast<std::size_t>(frame)>=texture->size())return {};
            texture=&(*texture)[static_cast<std::size_t>(frame)];
        }
        if(texture->is_object() && texture->contains("path"))texture=&(*texture)["path"];
        if(!texture->is_string())return {};
        auto path=texture->get<std::string>();return safeTexturePath(path) ? path : std::string{};
    }
    static nlohmann::json merge(std::vector<nlohmann::json> const& layers,bool firstWins,bool blockIds) {
        auto result=nlohmann::json::object();
        for(std::size_t n=0;n<layers.size();++n) {
            auto const index=firstWins?layers.size()-1-n:n;
            auto const& layer=layers[index];
            for(auto it=layer.begin();it!=layer.end();++it) {
                auto key=it.key();
                if(blockIds && key.find(':')==key.npos && key!="format_version") {
                    // Same-layer explicit namespace keeps the old lookup's
                    // precedence; higher-layer legacy IDs still override lower IDs.
                    if(layer.contains("minecraft:"+key))continue;
                    key="minecraft:"+key;
                }
                // Bedrock layers may override only sound (e.g. 1.21.70
                // terracotta). Retain inherited texture fields when the upper
                // block entry is an object and does not define them. Explicit
                // null/malformed texture definitions still replace lower art.
                if(blockIds && result.contains(key) && result[key].is_object() && it.value().is_object()) {
                    for(auto field=it.value().begin();field!=it.value().end();++field)
                        result[key][field.key()]=field.value();
                }else result[key]=it.value();
            }
        }
        return result;
    }
    static int orderHint(std::vector<nlohmann::json> const& layers,nlohmann::json const& winner) {
        if(winner.empty())return 0;
        auto first=layers.size(),last=layers.size();
        for(std::size_t i=0;i<layers.size();++i)if(!layers[i].empty()) {
            if(first==layers.size())first=i;last=i;
        }
        if(first==layers.size())return 2;
        bool const a=layers[first]==winner,b=layers[last]==winner;
        if(!a && !b)return 2; // Not an endpoint: do not guess stack priority.
        return a==b?0:a?-1:1;
    }
public:
    Catalog(std::string const& blockText,std::string const& terrainText,std::string const& itemText)
        :blocks(parse(blockText)),terrain(parse(terrainText)),items(parse(itemText)) {}
    static std::optional<Catalog> fromLayers(std::span<MetadataLayer const> layers,
        std::string const& winningBlocks,std::string const& winningTerrain) {
        if(layers.empty() || layers.size()>512)return {};
        std::vector<nlohmann::json> blockLayers,terrainLayers,terrainFiles;
        std::size_t bytes=winningBlocks.size()+winningTerrain.size();
        for(auto const& layer:layers) {
            bytes+=layer.blocks.size()+layer.terrain.size();
            if(bytes>32*1024*1024)return {};
            auto b=layer.blocks.empty()?nlohmann::json::object():parse(layer.blocks);
            auto t=layer.terrain.empty()?nlohmann::json::object():parse(layer.terrain);
            if(!b.is_object() || !t.is_object())return {};
            if(t.contains("texture_data") && !t["texture_data"].is_object())return {};
            blockLayers.push_back(std::move(b));terrainFiles.push_back(t);
            terrainLayers.push_back(t.value("texture_data",nlohmann::json::object()));
        }
        auto const wb=winningBlocks.empty()?nlohmann::json::object():parse(winningBlocks);
        auto const wt=winningTerrain.empty()?nlohmann::json::object():parse(winningTerrain);
        if(!wb.is_object() || !wt.is_object())return {};
        if(winningBlocks.empty() && std::any_of(layers.begin(),layers.end(),[](auto const& layer){return !layer.blocks.empty();}))return {};
        if(winningTerrain.empty() && std::any_of(layers.begin(),layers.end(),[](auto const& layer){return !layer.terrain.empty();}))return {};
        auto const bh=orderHint(blockLayers,wb),th=orderHint(terrainFiles,wt);
        if(bh==2 || th==2 || (bh && th && bh!=th))return {};
        bool firstWins=bh?bh<0:th?th<0:true;
        auto b=merge(blockLayers,firstWins,true),t=merge(terrainLayers,firstWins,false);
        if(!bh && !th && (b!=merge(blockLayers,false,true) || t!=merge(terrainLayers,false,false)))return {};
        Catalog result{std::string{},std::string{},std::string{}};
        result.blocks=std::move(b);result.terrain=nlohmann::json{{"texture_data",std::move(t)}};
        result.layerOrder=bh || th?(firstWins?"first":"last"):"equivalent";
        return result;
    }
    std::string_view order() const {return layerOrder;}
    std::size_t blockCount() const {return blocks.is_object()?blocks.size():0;}
    std::size_t terrainCount() const {return terrain.is_object() && terrain.contains("texture_data")?terrain["texture_data"].size():0;}
    std::string itemPath(std::string const& nativeIconName,int nativeFrame) const {return texturePath(items,nativeIconName,nativeFrame);}
    struct Faces {std::string top,left,right;};
    std::string terrainPath(std::string_view key,int frame=0) const {
        return texturePath(terrain,std::string{key},frame);
    }
    nlohmann::json const* blockEntry(std::string_view name) const {
        if(!blocks.is_object())return nullptr;
        std::string key{name};
        if(!blocks.contains(key) && name.starts_with("minecraft:"))key=std::string{name.substr(10)};
        if(!blocks.contains(key) || !blocks[key].is_object())return nullptr;
        return &blocks[key];
    }
    std::string facePath(std::string_view name,std::initializer_list<char const*> faces,bool carried=false) const {
        auto const* entry=blockEntry(name);
        if(!entry)return {};
        auto const* value=entry->contains("textures")?&(*entry)["textures"]:nullptr;
        if(carried && entry->contains("carried_textures")) {
            auto const& carry=(*entry)["carried_textures"];
            if(carry.is_string())value=&carry;
            else if(carry.is_object()){
                for(auto field:faces)if(carry.contains(field)){
                    auto const& face=carry[field];
                    return face.is_string()?terrainPath(face.get<std::string>()):std::string{};
                }
                if(carry.contains("all")){
                    auto const& face=carry["all"];
                    return face.is_string()?terrainPath(face.get<std::string>()):std::string{};
                }
            }else return {};
        }
        if(!value)return {};
        if(value->is_object()) {
            auto const* object=value;value=nullptr;
            for(auto field:faces)if(object->contains(field)){value=&(*object)[field];break;}
            if(!value && object->contains("all"))value=&(*object)["all"];
        }
        return value && value->is_string()?terrainPath(value->get<std::string>()):std::string{};
    }
    std::string blockPath(std::string_view name) const {
        return facePath(name,{"side","north","up","all"});
    }
    // Only use actual active-stack metadata. Do not guess texture filenames.
    std::string materialPath(Key const& key) const {
        if(auto path=facePath(key.block,{"side","north","up","all"},true);!path.empty())return path;
        if(!key.item.empty() && key.item!=key.block)
            if(auto path=facePath(key.item,{"side","north","up","all"},true);!path.empty())return path;
        // Some vanilla atlas entries are keyed by the exact flattened block ID.
        // Restrict this fallback to absent texture definitions (not malformed
        // explicit overrides), and never alias custom namespaces.
        auto direct=[&](std::string_view name){
            if(!name.starts_with("minecraft:"))return std::string{};
            auto const* entry=blockEntry(name);
            if(entry && (entry->contains("textures") || entry->contains("carried_textures")))return std::string{};
            return terrainPath(name.substr(10));
        };
        if(auto path=direct(key.block);!path.empty())return path;
        return direct(key.item);
    }
    Faces materialFaces(Key const& key) const {
        auto get=[&](std::string_view name){
            return Faces{facePath(name,{"up","top","all"},true),
                facePath(name,{"north","side","west","all"},true),
                facePath(name,{"east","side","south","all"},true)};
        };
        auto faces=get(key.block);
        if(faces.top.empty() || faces.left.empty() || faces.right.empty()){
            if(!key.item.empty() && key.item!=key.block){
                auto alternative=get(key.item);
                if(!alternative.top.empty() && !alternative.left.empty() && !alternative.right.empty())return alternative;
            }
            auto path=materialPath(key);
            if(!path.empty() && faces.top.empty() && faces.left.empty() && faces.right.empty())return {path,path,path};
        }
        return faces;
    }
};
} // namespace lholo::ui::icons
