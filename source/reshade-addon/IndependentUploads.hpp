#pragma once
#include "MaskWork.hpp"
#include "MappedBufferEvidence.hpp"
#include <deque>

namespace wuwa_part_marker {
class IndependentUploads {
    using Bytes=std::vector<uint8_t>;
    struct Entry {
        uint64_t serial{},size{},revision{};
        uint32_t heap{};
        std::shared_ptr<const Bytes> blob;
    };
    uintptr_t owner_{};
    uint64_t serial_{},used_{},copied_{};
    std::unordered_map<uint64_t,Entry> entries_;
    std::deque<std::pair<uint64_t,uint64_t>> fifo_;
    void forget(Entry& e){
        if(e.blob){used_-=e.size;e.blob.reset();}
        e.revision=++serial_;
    }
public:
    struct Request {uint64_t dest{},revision{},size{},source{},source_serial{};bool cpu{};};
    void create(uintptr_t owner,uint64_t id,uint64_t size,uint32_t heap){
        if(!owner_)owner_=owner;
        if(owner_!=owner)return;
        destroy(owner,id);
        if(size>=32768&&entries_.size()<65536)entries_[id]={++serial_,size,0,heap,{}};
    }
    void destroy(uintptr_t owner,uint64_t id){
        if(owner_!=owner)return;
        if(auto it=entries_.find(id);it!=entries_.end()){forget(it->second);entries_.erase(it);}
    }
    void release(uintptr_t owner){
        if(owner_==owner){entries_.clear();fifo_.clear();owner_=used_=copied_=0;}
    }
    Request begin(uintptr_t owner,uint64_t dest,uint64_t offset,uint64_t size,uint64_t source,uint64_t start){
        auto it=entries_.find(dest);
        if(owner!=owner_||it==entries_.end())return {};
        auto& e=it->second;
        forget(e);
        if(size==UINT64_MAX)size=e.size;
        if(offset||size!=e.size||size>4194304||(size%8&&size%12)||
           e.heap!=static_cast<uint32_t>(reshade::api::memory_heap::default_)||copied_+size>128ull*1024*1024)return {};
        uint64_t serial{};
        if(source){
            auto src=entries_.find(source);
            if(src==entries_.end()||src->second.heap!=2||start>src->second.size||size>src->second.size-start)return {};
            serial=src->second.serial;
        }
        copied_+=size;
        return {dest,e.revision,size,source,serial,source!=0};
    }
    static Bytes read(const Request& q,const void* ptr){
        Bytes out;out.reserve(q.size);
        for(size_t pos=0;ptr&&pos<q.size;){
            const size_t n=std::min<size_t>(65536,q.size-pos);
            Bytes part;
            if(!MappedBuffers::copy_visible(static_cast<const unsigned char*>(ptr)+pos,n,part))return {};
            out.insert(out.end(),part.begin(),part.end());pos+=n;
        }
        return out;
    }

    void finish(Request q,Bytes bytes){
        auto it=entries_.find(q.dest);
        if(it==entries_.end()||it->second.revision!=q.revision||bytes.size()!=q.size)return;
        auto src=entries_.find(q.source);
        if(q.source&&(src==entries_.end()||src->second.serial!=q.source_serial))return;
        while(used_+q.size>48ull*1024*1024){
            const auto [id,rev]=fifo_.front();fifo_.pop_front();
            auto old=entries_.find(id);
            if(old!=entries_.end()&&old->second.revision==rev)forget(old->second);
        }
        it->second.blob=std::make_shared<const Bytes>(std::move(bytes));
        fifo_.emplace_back(q.dest,q.revision);used_+=q.size;
    }
    bool input(uintptr_t owner,std::array<uint64_t,3> ids,wuwa_independent::Binding& key,wuwa_independent::Input& in)const{
        if(owner!=owner_)return false;
        key.handles=ids;
        auto blobs=std::array{&in.indices,&in.points,&in.weights};
        for(size_t i=0;i<ids.size();++i){
            auto it=entries_.find(ids[i]);
            if(it==entries_.end()||!it->second.blob)return false;
            const auto& e=it->second;
            key.streams[i]={e.serial,e.revision};
            *blobs[i]=e.blob;
        }
        return in.indices->size()%12==0&&in.points->size()%12==0&&in.points->size()/12*in.stride==in.weights->size();
    }
};
}
