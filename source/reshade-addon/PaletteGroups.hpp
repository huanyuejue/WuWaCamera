#pragma once
#include "AutoSkin.hpp"
#include <bitset>
#include <algorithm>
namespace wuwa_independent {
using Slots=std::bitset<256>;
struct Group {uint32_t begin,end;bool operator==(const Group&)const=default;};
inline bool packed(const Slots& s){
    return s.any() && (s & ~(s<<1)).count()==1 && s[0];
}
// Some offline LOD fixtures exceed the current renderer's 63-draw tracking limit.
// Inputs already normalized and validated by prepare.
inline constexpr unsigned range_limit=127;
inline std::vector<Group> partition(std::span<const wuwa_auto_skin::Run> runs,
        std::span<const uint32_t> indices, std::span<const std::array<uint8_t,16>> blend){
    const auto n=static_cast<uint32_t>(runs.size());
    std::vector<Group> single;
    for(uint32_t i=0;i<n;i++)single.push_back({i,i+1});
    if(n<2||n>range_limit)return single;
    std::vector<Slots> masks(n);
    std::vector<uint32_t> seen(blend.size());
    std::vector<unsigned> shared(n);
    uint32_t next=0;
    for(uint32_t i=0;i<n;i++){
        const auto& r=runs[i];
        if(r.first!=next)return single;
        next+=r.count;
        for(auto v:indices.subspan(r.first,r.count)){
            if(seen[v]==i+1)continue;
            if(i&&seen[v]==i)++shared[i];
            seen[v]=i+1;
            for(size_t k=0;k<8;k++)if(blend[v][k+8])masks[i].set(blend[v][k]);
        }
        if(masks[i].none())return single;
    }
    if(next!=indices.size())return single;
    std::array<std::bitset<range_limit+1>,range_limit+1> edges{};
    std::array<int,range_limit+1> prefix,suffix;
    prefix.fill(-1);suffix.fill(-1);prefix[0]=suffix[n]=0;
    for(uint32_t i=0;i<n;i++){
        Slots merged;
        for(uint32_t j=i+1;j<=n;j++){
            merged|=masks[j-1];
            if(!packed(merged))continue;
            edges[i].set(j);
            if(prefix[i]>=0)prefix[j]=std::max(prefix[j],prefix[i]+1);
        }
    }
    std::vector<Group> dense;
    if(prefix[n]<0)dense=single;
    else{
        for(uint32_t j=n;j>0;j--)if(suffix[j]>=0)
            for(uint32_t i=0;i<j;i++)if(edges[i][j])suffix[i]=std::max(suffix[i],suffix[j]+1);
        uint32_t first=0;
        for(uint32_t j=1;j<=n;j++){
            if(prefix[j]<0||suffix[j]<0||prefix[j]+suffix[j]!=prefix[n])continue;
            Slots merged;
            size_t largest=0;
            for(uint32_t k=first;k<j;k++){merged|=masks[k];largest=std::max(largest,masks[k].count());}
            if(edges[first][j]&&!packed(masks[first])&&!packed(masks[j-1])&&largest*2<=merged.count())
                dense.push_back({first,j});
            else for(uint32_t k=first;k<j;k++)dense.push_back({k,k+1});
            first=j;
        }
    }
    std::vector<Group> result;
    bool previous_single=false;
    for(auto g:dense){
        const bool singleton=g.end==g.begin+1;
        if(previous_single&&singleton&&shared[g.begin]>=3)result.back().end=g.end;
        else result.push_back(g);
        previous_single=singleton;
    }
    return result;
}
}
