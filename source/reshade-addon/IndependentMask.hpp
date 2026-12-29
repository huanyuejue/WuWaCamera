#pragma once
#include "AutoSkin.hpp"
#include "PaletteGroups.hpp"
#include "Shape.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <tuple>

namespace wuwa_independent {
using namespace wuwa_auto_skin;
using Blend=std::array<uint8_t,16>;
struct Key {
    std::array<int32_t,3> point{};
    std::array<uint8_t,8> weights{};
    uint8_t amount{};
    auto operator<=>(const Key&)const=default;
};
struct Anchor {Key key;uint8_t flags{};};
struct Base {
    uint32_t family{};
    Point neck{},head{};
    std::vector<Anchor> anchors;
};
}
#include "Alignment.hpp"
namespace wuwa_independent {
struct Streams {
    uint32_t family{},stride{};
    std::span<const Point> points;
    std::span<const uint8_t> weights;
    std::span<const uint32_t> indices;
    std::span<const Run> draws;
};
struct Evidence {
    uint32_t known{},unresolved{},suppressed{},head{},hair{};
};
struct Candidate {Plan plan;Evidence evidence;std::vector<Group> groups;};
struct Vote {
    std::array<std::array<int32_t,3>,3> positions{};
    int label=-1;
    unsigned count{};
    void add(const Anchor& a){
        if(label==-1)label=a.flags;
        if(label!=a.flags){label=-2;return;}
        if(count==3)return;
        for(unsigned i=0;i<count;i++)if(positions[i]==a.key.point)return;
        positions[count++]=a.key.point;
    }
    bool known()const{return label>=0&&count==3;}
};

// Prepare only on an offline/worker thread. No device calls or changes to the
// active AutoSkin snapshot. The caller supplies a unique immutable plan id.
inline std::optional<Candidate> prepare(const Base& base,const Streams& input,uint64_t id,const wuwa_shape::Forest& model){
    const auto nv=input.points.size();
    if(!id||!base.family||base.family!=input.family||base.anchors.empty()||!nv||
       nv>4*1024*1024/sizeof(Point)||input.indices.empty()||input.indices.size_bytes()>4*1024*1024||
       input.indices.size()%3||(input.stride!=8&&input.stride!=16)||input.weights.size()!=nv*input.stride||
       input.draws.empty())return {};
    for(auto i:input.indices)if(i>=nv)return {};
    std::vector<Run> runs(input.draws.begin(),input.draws.end());
    if(std::any_of(runs.begin(),runs.end(),[](const Run& r){return !r.selected;}))return {};
    std::sort(runs.begin(),runs.end(),[](auto a,auto b){return std::tie(a.first,a.count)<std::tie(b.first,b.count);});
    runs.erase(std::unique(runs.begin(),runs.end(),[](auto a,auto b){return a.first==b.first&&a.count==b.count;}),runs.end());
    size_t end=0;
    bool complete=true;
    for(auto& r:runs){
        if(!r.count||r.first%3||r.count%3||r.first<end||r.first>input.indices.size()||
           r.count>input.indices.size()-r.first)return {};
        if(r.first!=end)complete=false;
        end=size_t(r.first)+r.count;
    }
    if(runs.size()>range_limit)return {};
    complete=complete&&end==input.indices.size();
    std::vector<Blend> blend(nv);
    std::vector<Key> keys(nv);
    const auto lanes=input.stride/2;
    for(size_t i=0;i<nv;i++){
        auto& key=keys[i];
        for(int j=0;j<3;j++){
            const double scaled=double(input.points[i][j])*100;
            if(!std::isfinite(scaled)||std::abs(scaled)>2147483646.)return {};
            key.point[j]=static_cast<int32_t>(std::nearbyint(scaled));
        }
        const auto src=input.weights.data()+i*input.stride;
        unsigned sum=0,k=0;
        for(unsigned j=0;j<lanes;j++){
            const auto weight=src[lanes+j];
            blend[i][j]=src[j];blend[i][8+j]=weight;sum+=weight;
            if(weight)key.weights[k++]=weight;
        }
        if(sum!=255)return {};
        std::sort(key.weights.begin(),key.weights.begin()+k);
    }
    auto corrected=alignment::correct(base,input.points,keys);
    const std::span<const Point> points=corrected.empty()?input.points:std::span<const Point>(corrected);
    if(!corrected.empty())for(size_t i=0;i<nv;i++)for(unsigned j=0;j<3;j++){
        const double x=double(points[i][j])*100;
        if(std::abs(x)>2147483646.)return {};
        keys[i].point[j]=static_cast<int32_t>(std::nearbyint(x));
    }
    Candidate out;
    auto& plan=out.plan;
    plan.family=base.family;plan.id=id;plan.label="Independent";
    plan.indices.resize(input.indices.size_bytes());
    std::memcpy(plan.indices.data(),input.indices.data(),plan.indices.size());
    plan.tags.resize(input.indices.size()/3);
    std::vector<uint32_t> visited(nv);
    std::vector<bool> unknown(nv);
    uint32_t serial=0;
    out.groups=partition(runs,input.indices,blend);
    std::array<float,6> geo{};
    std::copy(base.neck.begin(),base.neck.end(),geo.begin());
    std::copy(base.head.begin(),base.head.end(),geo.begin()+3);
    for(const auto group:out.groups){
        ++serial;
        const auto first=runs[group.begin].first;
        const auto& last=runs[group.end-1];
        const auto section=input.indices.subspan(first,last.first+last.count-first);
        std::array<Vote,256> votes{};
        std::array<bool,256> used{};
        std::vector<uint32_t> vertices;
        for(auto i:section){
            if(visited[i]==serial)continue;
            visited[i]=serial;vertices.push_back(i);
            const auto& b=blend[i];auto key=keys[i];
            for(unsigned j=0;j<lanes;j++){
                if(!b[j+8])continue;
                used[b[j]]=true;
                key.amount=b[j+8];
                if(std::count(key.weights.begin(),key.weights.end(),key.amount)!=1)continue;
                const auto it=std::lower_bound(base.anchors.begin(),base.anchors.end(),key,
                    [](const Anchor& a,const Key& k){return a.key<k;});
                if(it!=base.anchors.end()&&it->key==key)votes[b[j]].add(*it);
            }
        }
        bool needs_shape=false;
        std::array<uint8_t,256> palette{};
        for(unsigned j=0;j<256;j++)if(used[j]){
            if(votes[j].known()){++out.evidence.known;palette[j]=uint8_t(votes[j].label);}
            else {++out.evidence.unresolved;needs_shape=true;}
        }
        // An unseen variant elsewhere must not disable a well-supported hair section.
        // Never extrapolate over mixed body slots or across an index gap.
        bool hair_section=false;
        if(!complete&&needs_shape){
            unsigned slots=0,hair_slots=0;
            bool head_only=true;
            for(unsigned j=0;j<256;++j)if(used[j]){
                ++slots;
                if(!votes[j].known())continue;
                if(!(palette[j]&1))head_only=false;
                if(palette[j]&2)++hair_slots;
            }
            hair_section=head_only&&hair_slots>=3&&hair_slots*4>=slots*3&&
                std::all_of(vertices.begin(),vertices.end(),[&](auto i){return points[i][2]>=base.neck[2];});
        }
        if((complete||hair_section)&&needs_shape){
            std::vector<wuwa_shape::X> x(256);
            std::array<wuwa_shape::Votes,256> predictions{};
            if(wuwa_shape::features(points.data(),blend.data(),int(nv),section.data(),int(section.size()),geo.data(),x.data())<=0)return {};
            wuwa_shape::predict(model,x.data(),predictions.data());
            for(unsigned j=0;j<256;j++)if(used[j]&&!votes[j].known()){
                const auto& v=predictions[j];
                palette[j]=uint8_t(std::max_element(v.begin(),v.end())-v.begin());
                if(!(palette[j]&1))hair_section=false;
            }
        }
        const bool conservative=!complete&&!hair_section;
        if(conservative)for(auto i:vertices){
            unknown[i]=false;
            for(unsigned j=0;j<lanes;j++)
                if(blend[i][8+j]&&!votes[blend[i][j]].known()){
                    unknown[i]=true;
                    palette[blend[i][j]]=0;
                }
        }
        for(auto k=group.begin;k<group.end;++k){
            const auto& r=runs[k];
            const auto tri=input.indices.subspan(r.first,r.count);
            const auto tags=classify(points,tri,blend,palette,base.neck,base.head);
            for(size_t t=0;t<tags.size();t++){
                auto tag=uint8_t(tags[t]&3);
                if(!tag)continue;
                if(conservative&&(unknown[tri[3*t]]||unknown[tri[3*t+1]]||unknown[tri[3*t+2]])){
                    unsigned support[2]{};
                    for(unsigned v=0;v<3;v++){
                        const auto& b=blend[tri[3*t+v]];
                        for(unsigned j=0;j<lanes;j++)for(unsigned bit=0;bit<2;bit++)
                            if(palette[b[j]]&(1u<<bit))support[bit]+=b[8+j];
                    }
                    for(unsigned bit=0;bit<2;bit++)if(support[bit]<383)tag&=uint8_t(~(1u<<bit));
                    if(tag!=(tags[t]&3))++out.evidence.suppressed;
                }
                plan.tags[r.first/3+t]=tag;
                out.evidence.head+=tag&1;out.evidence.hair+=(tag>>1)&1;
            }
        }
    }
    if(!out.evidence.known||(!out.evidence.head&&!out.evidence.hair))return {};
    plan.runs=std::move(runs);
    return out;
}
}
