#pragma once
#include "MarkerPack.h"
#include <algorithm>
#include <span>
#include <unordered_map>

// Category membership only: no geometry, textures, behavior results or saved
// choices live here. Build once per pack adoption; select again only after a
// category/filter change or map transition, on the normal UI thread.
namespace AssetSelection {
template<class T> class Range {
    const std::vector<T>* source_;
    std::span<const size_t> indices_;
    size_t count_;
    bool indexed_;
public:
    struct Iterator {
        const Range* range;
        size_t position;
        const T& operator*() const {return (*range->source_)[range->indexed_ ? range->indices_[position] : position];}
        Iterator& operator++(){++position;return *this;}
        bool operator!=(const Iterator& other) const {return position!=other.position;}
    };
    explicit Range(const std::vector<T>& source):source_(&source),count_(source.size()),indexed_(false){}
    Range(const std::vector<T>& source,std::span<const size_t> indices):source_(&source),indices_(indices),count_(indices.size()),indexed_(true){}
    Iterator begin() const {return {this,0};}
    Iterator end() const {return {this,count_};}
    size_t size() const {return count_;}
};
class Index {
    struct References {std::vector<size_t> markers,trails;};
    struct PackIndex {
        const TacoPack::Pack* pack=nullptr;
        std::unordered_map<uint32_t,std::unordered_map<const TacoPack::Category*,References>> maps;
        References selected;
    };
    std::vector<PackIndex> packs_;
    std::unordered_map<const TacoPack::Pack*,size_t> lookup_;
    uint32_t map_=0;
    bool dirty_=true;
    size_t markers_=0,trails_=0,visited_=0;
    uint64_t rebuilds_=0;
    const References* Find(const TacoPack::Pack& pack) const {
        const auto found=lookup_.find(&pack);
        return found==lookup_.end() ? nullptr : &packs_[found->second].selected;
    }
public:
    void Clear(){packs_.clear();lookup_.clear();map_=0;dirty_=true;markers_=trails_=visited_=0;}
    void Invalidate(){dirty_=true;}
    void Build(const std::vector<TacoPack::Pack>& packs) {
        Clear();packs_.reserve(packs.size());
        for(const auto& pack:packs) {
            lookup_[&pack]=packs_.size();packs_.emplace_back();auto& index=packs_.back();index.pack=&pack;
            for(size_t i=0;i<pack.markers.size();++i){const auto& marker=pack.markers[i];
                if(marker.category)index.maps[marker.map][marker.category].markers.push_back(i);}
            for(size_t i=0;i<pack.trails.size();++i){const auto& trail=pack.trails[i];
                if(trail.category)index.maps[trail.map][trail.category].trails.push_back(i);}
        }
    }
    bool Update(uint32_t map) {
        if(!dirty_&&map_==map)return false;
        map_=map;dirty_=false;markers_=trails_=visited_=0;++rebuilds_;
        for(auto& index:packs_) {
            // Release selected references when branches turn off; keep the tiny
            // membership index so re-enabling never reparses a pack or texture.
            References selected;
            const auto found=index.maps.find(map);
            if(map&&found!=index.maps.end()) {
                const auto visit=[&](auto&& self,const TacoPack::Category& category)->void {
                    ++visited_;
                    if(!category.visible||category.searchFiltered)return;
                    const auto categoryAssets=found->second.find(&category);
                    if(categoryAssets!=found->second.end()) {
                        selected.markers.insert(selected.markers.end(),categoryAssets->second.markers.begin(),categoryAssets->second.markers.end());
                        selected.trails.insert(selected.trails.end(),categoryAssets->second.trails.begin(),categoryAssets->second.trails.end());
                    }
                    for(const auto& child:category.children)self(self,*child);
                };
                visit(visit,index.pack->root);
                // Retain XML/source order for transparency, sticky ties, info
                // ties and activation order, independent of category order.
                std::sort(selected.markers.begin(),selected.markers.end());
                std::sort(selected.trails.begin(),selected.trails.end());
            }
            index.selected=std::move(selected);
            markers_+=index.selected.markers.size();trails_+=index.selected.trails.size();
        }
        return true;
    }
    Range<TacoPack::Marker> Markers(const TacoPack::Pack& pack) const {
        const auto* refs=Find(pack);return {pack.markers,refs ? std::span<const size_t>(refs->markers) : std::span<const size_t>{}};
    }
    Range<TacoPack::Trail> Trails(const TacoPack::Pack& pack) const {
        const auto* refs=Find(pack);return {pack.trails,refs ? std::span<const size_t>(refs->trails) : std::span<const size_t>{}};
    }
    size_t Markers() const {return markers_;}
    size_t Trails() const {return trails_;}
    size_t VisitedCategories() const {return visited_;}
    uint64_t Rebuilds() const {return rebuilds_;}
};
inline Range<TacoPack::Marker> Markers(const TacoPack::Pack& pack,const Index* index) {
    return index ? index->Markers(pack) : Range<TacoPack::Marker>(pack.markers);
}
inline Range<TacoPack::Trail> Trails(const TacoPack::Pack& pack,const Index* index) {
    return index ? index->Trails(pack) : Range<TacoPack::Trail>(pack.trails);
}
}
