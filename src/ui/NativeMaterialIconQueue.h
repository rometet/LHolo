#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lholo::ui::native_icons {
struct Key {std::string item;int aux{};auto operator<=>(Key const&) const=default;};
constexpr unsigned Tile=64, Gutter=4, Pitch=Tile+Gutter, MaxBatch=4, Height=Tile+2*Gutter;
struct Batch {
    std::uint64_t generation{},ticket{},time{};
    unsigned width{},height{},x{},y{};
    std::vector<Key> keys;
    std::vector<bool> valid;
    unsigned captureWidth() const {return Gutter+Pitch*static_cast<unsigned>(keys.size());}
};
// Render owner exchanges only item identifiers and integer screen rectangles.
class Queue {
    std::mutex mutex;
    std::uint64_t generation{},ticket{},lastPresent{};
    unsigned width{},height{};
    bool enabled{},busy{};
    std::deque<Key> pending;
    std::set<Key> requested;
    std::optional<Batch> rendered;
    void clearLocked(){pending.clear();requested.clear();rendered.reset();busy=false;++ticket;}
public:
    void configure(std::uint64_t revision,unsigned w,unsigned h,bool active,std::uint64_t now){
        std::lock_guard lock(mutex);
        if(revision!=generation || w!=width || h!=height || !active)clearLocked();
        generation=revision;width=w;height=h;enabled=active;lastPresent=now;
    }
    void reset(){std::lock_guard lock(mutex);clearLocked();enabled=false;}
    void request(Key const& key){
        std::lock_guard lock(mutex);
        if(!enabled || key.item.empty() || key.item.size()>256 || key.aux<0 || key.aux>32767 ||
            requested.size()>=128 || !requested.insert(key).second)return;
        pending.push_back(key);
    }
    std::optional<Batch> takeNative(std::uint64_t now){
        std::lock_guard lock(mutex);
        if(!enabled || busy || pending.empty() || now-lastPresent>250 || width<800 || height<600)return {};
        Batch b{generation,++ticket,now,width,height,0,0,{},{}};
        while(!pending.empty() && b.keys.size()<MaxBatch){b.keys.push_back(std::move(pending.front()));pending.pop_front();}
        b.x=(width-b.captureWidth())/2;b.y=(height-Height)/2;
        b.valid.resize(b.keys.size());busy=true;return b;
    }
    bool publish(Batch b){
        std::lock_guard lock(mutex);
        if(!enabled || !busy || b.ticket!=ticket || b.generation!=generation)return false;
        rendered=std::move(b);return true;
    }
    std::optional<Batch> takeRendered(){
        std::lock_guard lock(mutex);
        auto b=std::move(rendered);rendered.reset();return b;
    }
    void complete(Batch const& b){
        std::lock_guard lock(mutex);
        if(b.ticket!=ticket || b.generation!=generation)return;
        for(auto const& key:b.keys)requested.erase(key);
        rendered.reset();busy=false;
    }
};
inline Queue& queue(){static Queue q;return q;}
// Captured background is intentionally opaque and neutral; sentinel pixels
// lie outside tiles and are never exposed to the material table.
inline bool markerMatches(std::uint8_t const* p,bool bgra,bool magenta){
    auto r=p[bgra?2:0],g=p[1],b=p[bgra?0:2];
    return magenta?(r>210 && g<45 && b>210):(r<45 && g>210 && b<45);
}
}
