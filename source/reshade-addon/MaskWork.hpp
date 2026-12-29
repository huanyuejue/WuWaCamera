#pragma once
#include "MaskArchive.hpp"
#include "deferred_pipeline.hpp"

namespace wuwa_independent {
inline std::shared_ptr<const Base> reference(std::span<const uint8_t> bytes){
    if(bytes.size()<=28||(bytes.size()-28)%22)return {};
    auto b=std::make_shared<Base>();
    auto take=[&](void* dest,size_t n){std::memcpy(dest,bytes.data(),n);bytes=bytes.subspan(n);};
    take(&b->family,4);take(b->neck.data(),12);take(b->head.data(),12);
    b->anchors.resize(bytes.size()/22);
    for(auto& a:b->anchors){
        take(a.key.point.data(),12);take(a.key.weights.data(),8);
        take(&a.key.amount,1);take(&a.flags,1);
    }
    std::sort(b->anchors.begin(),b->anchors.end(),[](const auto& a,const auto& c){return a.key<c.key;});
    return b;
}
inline std::shared_ptr<const wuwa_shape::Forest> load_forest(std::span<const uint8_t> bytes){
    using namespace wuwa_shape;
    static_assert(sizeof(Node)==20);
    if(bytes.size()<8||std::memcmp(bytes.data(),"WWRF0056",8))return {};
    bytes=bytes.subspan(8);
    auto model=std::make_shared<Forest>();
    for(unsigned i=0;i<80;i++){
        if(bytes.size()<4)return {};
        uint32_t n{};std::memcpy(&n,bytes.data(),4);bytes=bytes.subspan(4);
        if(!n||n>bytes.size()/sizeof(Node))return {};
        auto& tree=model->trees.emplace_back(n);
        std::memcpy(tree.data(),bytes.data(),n*sizeof(Node));bytes=bytes.subspan(n*sizeof(Node));
        for(int j=0;j<int(n);j++){
            const auto& node=tree[j];
            if(node.label<0||node.label>=5||node.col< -1||node.col>=D||!std::isfinite(node.split))return {};
            if(node.col>=0&&(node.left<=j||node.right<=j||node.left>=int(n)||node.right>=int(n)))return {};
        }
    }
    if(!bytes.empty())return {};
    return model;
}
inline std::span<const uint8_t> embedded(HMODULE module,unsigned id){
    const auto r=FindResourceW(module,MAKEINTRESOURCEW(id),MAKEINTRESOURCEW(10));
    auto loaded=r?LoadResource(module,r):nullptr;
    const auto* bytes=loaded?static_cast<const uint8_t*>(LockResource(loaded)):nullptr;
    if(!bytes)return {};
    return {bytes,SizeofResource(module,r)};
}
struct Binding {
    uint64_t owner{},pawn{},mesh{},asset{},generation{};
    uint32_t family{};
    // Resource generation and observed write revision for index, position and weights.
    std::array<std::array<uint64_t,2>,3> streams{};
    std::array<uint64_t,3> handles{};
    uint64_t range_revision{};
    bool operator==(const Binding&)const=default;
};
struct Input {
    std::shared_ptr<const Base> base;
    std::shared_ptr<FamilyCache> cache;
    std::shared_ptr<const wuwa_shape::Forest> model;
    std::shared_ptr<const std::vector<uint8_t>> points;
    std::shared_ptr<const std::vector<uint8_t>> weights;
    std::shared_ptr<const std::vector<uint8_t>> indices;
    std::vector<Run> draws;
    uint32_t stride{};
};
// The renderer serializes schedule, lookup and resource events under its runtime
// mutex. The worker only publishes through a detached slot. No device access.
class Work {
    struct Slot {
        Binding binding;
        Input pending;
        std::atomic<std::shared_ptr<const Candidate>> candidate;
        Slot(Binding key,const Input& data):binding(key),pending(data){}
    };
    std::array<std::shared_ptr<Slot>,4> entries_{};
    size_t next_=0;
    static bool same_actor(const Binding& a,const Binding& b){
        return a.owner==b.owner&&a.pawn==b.pawn&&a.mesh==b.mesh&&a.asset==b.asset&&a.generation==b.generation&&a.family==b.family;
    }
    static bool replaced(const Binding& old,const Binding& key){
        if(!same_actor(old,key)||old.handles==key.handles)return true;
        for(unsigned i=0;i<3;i++)for(unsigned j=0;j<3;j++)
            if(old.handles[i]==key.handles[j]&&old.streams[i]!=key.streams[j])return true;
        return false;
    }
    static void build(std::weak_ptr<Slot> token,uint64_t plan_id){
        auto pending=token.lock();
        if(!pending)return;
        auto in=std::move(pending->pending);
        pending.reset();
        if(in.points->size()%sizeof(Point)||in.indices->size()%4)return;
        std::vector<Point> points(in.points->size()/sizeof(Point));
        std::vector<uint32_t> indices(in.indices->size()/4);
        std::memcpy(points.data(),in.points->data(),in.points->size());
        std::memcpy(indices.data(),in.indices->data(),in.indices->size());
        const Streams data{in.cache?in.cache->family:in.base->family,in.stride,points,*in.weights,indices,in.draws};
        if(in.cache)in.base=in.cache->select(data);
        if(!in.base||token.expired())return;
        auto result=prepare(*in.base,data,plan_id,*in.model);
        auto target=token.lock();
        if(result&&target)target->candidate.store(std::make_shared<const Candidate>(std::move(*result)));
    }
public:
    void invalidate(){entries_={};next_=0;}
    void retire(const Binding& key){
        for(auto& slot:entries_)if(slot&&slot->binding==key)slot.reset();
    }
    void resource_changed(uint64_t owner,uint64_t handle){
        for(auto& slot:entries_)if(slot&&slot->binding.owner==owner){
            const auto& ids=slot->binding.handles;
            if(std::find(ids.begin(),ids.end(),handle)!=ids.end())slot.reset();
        }
    }
    // Exact key includes resource lifetime, writes and the caller's range version.
    // A duplicate pending or ready request reuses its original plan id.
    bool schedule(wuwa_tfr::PreparationQueue& queue,const Binding& key,const Input& in,uint64_t plan_id){
        for(auto& slot:entries_)if(slot&&slot->binding==key)return true;
        for(auto& slot:entries_)if(slot&&replaced(slot->binding,key))slot.reset();
        if(!key.owner||!key.pawn||!key.mesh||!key.generation||!key.range_revision||!plan_id||
           !in.model||in.model->trees.empty()||(!in.base&&!in.cache)||!in.points||!in.weights||!in.indices||
           in.points->empty()||in.indices->empty()||(in.cache?in.cache->family:in.base->family)!=key.family)return false;
        for(unsigned i=0;i<3;i++)if(!key.handles[i]||!key.streams[i][0]||!key.streams[i][1])return false;
        auto it=std::find(entries_.begin(),entries_.end(),nullptr);
        if(it==entries_.end()){
            it=entries_.begin()+next_;
            next_=(next_+1)%entries_.size();
        }
        auto slot=std::make_shared<Slot>(key,in);
        if(!queue.submit([token=std::weak_ptr<Slot>(slot),plan_id]{build(token,plan_id);}))return false;
        *it=std::move(slot);
        return true;
    }
    // Existing native identity, exact index match and coverage checks still apply downstream.
    std::shared_ptr<const Candidate> lookup(const Binding& key,uint32_t first,uint32_t count,
                                             unsigned mode)const{
        if(!mode||mode>3)return {};
        auto it=std::find_if(entries_.begin(),entries_.end(),[&](const auto& s){return s&&s->binding==key;});
        if(it==entries_.end())return {};
        const auto p=(*it)->candidate.load();
        if(!p||((mode&1)&&!p->evidence.head)||((mode&2)&&!p->evidence.hair))return {};
        for(const auto& draw:p->plan.runs)
            if(draw.first==first&&draw.count==count&&draw.selected)return p;
        return {};
    }
};
}
