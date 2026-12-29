#pragma once
#include "IndependentMask.hpp"
#include "TopologyPayload.hpp"
#include <map>
#include <bit>
#include <memory>

namespace wuwa_independent {
inline uint32_t archive_crc(std::span<const uint8_t> data){
    static constexpr auto table=[]{
        std::array<uint32_t,256> t{};
        for(uint32_t i=0;i<256;++i){
            auto c=i;
            for(int b=0;b<8;++b)c=(c>>1)^((c&1)?0xedb88320u:0);
            t[i]=c;
        }
        return t;
    }();
    uint32_t value=~0u;
    for(auto byte:data)value=(value>>8)^table[(value^byte)&255];
    return ~value;
}
struct ReferenceBlock {
    uint32_t family,kind,offset,size,raw,crc;
};
static_assert(sizeof(ReferenceBlock)==24);
class Archive {
    std::span<const uint8_t> data_;
    std::map<uint32_t,std::vector<ReferenceBlock>> groups_;
public:
    bool open(std::span<const uint8_t> bytes){
        groups_.clear();data_={};
        if(bytes.size()<16||std::memcmp(bytes.data(),"WWMASK03",8))return false;
        uint32_t count,crc;
        std::memcpy(&count,bytes.data()+8,4);std::memcpy(&crc,bytes.data()+12,4);
        if(!count||count>(bytes.size()-16)/24)return false;
        const auto index=bytes.subspan(16,count*24ull);
        if(archive_crc(index)!=crc)return false;
        auto payload=bytes.subspan(16+index.size());
        decltype(groups_) groups;
        size_t offset=0;
        for(size_t i=0;i<count;++i){
            ReferenceBlock b;
            std::memcpy(&b,index.data()+i*24,24);
            if(!b.family||b.kind>3||b.offset!=offset||b.size<=40||b.size>payload.size()-offset||
               b.raw<=28||(b.raw-28)%22||b.raw>64*1024*1024)return false;
            groups[b.family].push_back(b);
            offset+=b.size;
        }
        if(offset!=payload.size())return false;
        groups_=std::move(groups);data_=payload;return true;
    }
    size_t families()const{return groups_.size();}
    auto find(uint32_t family)const->const std::vector<ReferenceBlock>*{
        auto it=groups_.find(family);
        return it==groups_.end()?nullptr:&it->second;
    }
    std::shared_ptr<const Base> decode(const ReferenceBlock& block)const{
        const auto bytes=data_.subspan(block.offset,block.size);
        uint32_t size;
        std::memcpy(&size,bytes.data()+32,4);
        if(!size||size%23||size/23>(block.raw-28)/22)return {};
        std::vector<uint8_t> planes;
        try{planes=wuwa_topology::unpack_payload(bytes.subspan(24));}
        catch(const std::runtime_error&){return {};}
        const size_t rows=planes.size()/23;
        auto base=std::make_shared<Base>();
        base->family=block.family;
        std::memcpy(base->neck.data(),bytes.data(),12);
        std::memcpy(base->head.data(),bytes.data()+12,12);
        const size_t count=(block.raw-28)/22;
        base->anchors.reserve(count);
        std::vector<uint8_t> raw(block.raw);
        std::memcpy(raw.data(),&block.family,4);
        std::memcpy(raw.data()+4,bytes.data(),24);
        std::array<uint32_t,3> point{};
        for(size_t row=0;row<rows;++row){
            auto word=[&](size_t c){
                const auto* p=planes.data()+row+c*rows;
                return uint32_t(p[0])|(uint32_t(p[rows])<<8)|(uint32_t(p[2*rows])<<16)|(uint32_t(p[3*rows])<<24);
            };
            Anchor a{};
            for(unsigned j=0;j<3;++j){
                point[j]+=word(4*j);
                a.key.point[j]=std::bit_cast<int32_t>(point[j]);
            }
            unsigned sum=0;
            for(unsigned j=0;j<7;++j){a.key.weights[j]=planes[(12+j)*rows+row];sum+=a.key.weights[j];}
            if(sum>255)return {};
            a.key.weights[7]=uint8_t(255-sum);
            uint32_t bits=word(19);
            for(unsigned j=0;j<8;++j,bits>>=4){
                if(!(bits&15))continue;
                if((bits&15)>8||!a.key.weights[j]||base->anchors.size()>=count)return {};
                a.key.amount=a.key.weights[j];a.flags=uint8_t((bits&15)-1);
                if(!base->anchors.empty()&&!(base->anchors.back().key<a.key))return {};
                auto* out=raw.data()+28+base->anchors.size()*22;
                std::memcpy(out,a.key.point.data(),12);std::memcpy(out+12,a.key.weights.data(),8);
                out[20]=a.key.amount;out[21]=a.flags;
                base->anchors.push_back(a);
            }
        }
        if(base->anchors.size()!=count||archive_crc(raw)!=block.crc)return {};
        return base;
    }
};

// Each owner keeps one family. Only PreparationQueue's single worker accesses decoded references.
class FamilyCache {
    struct Entry {uint32_t kind;std::shared_ptr<const Base> base;};
    const Archive& archive_;
    std::vector<Entry> loaded_;
    bool attempted_{};
public:
    const uint32_t family;
    FamilyCache(const Archive& archive,uint32_t id):archive_(archive),family(id){}
    size_t decoded()const{return loaded_.size();}
    std::shared_ptr<const Base> select(const Streams& input){
        if(!attempted_){
            attempted_=true;
            auto blocks=archive_.find(family);
            if(!blocks)return {};
            for(const auto& block:*blocks){
                auto base=archive_.decode(block);
                if(!base){loaded_.clear();return {};}
                loaded_.push_back({block.kind,std::move(base)});
            }
        }
        if(loaded_.empty())return {};
        if(loaded_.size()==1)return loaded_.front().base;
        // Count distinct multi-weight positions from observed draws only, not unseen variants.
        if((input.stride!=8&&input.stride!=16)||input.weights.size()!=input.points.size()*input.stride)return {};
        std::vector<Key> tokens;
        std::vector<bool> seen(input.points.size());
        const unsigned lanes=input.stride/2;
        for(auto run:input.draws){
            if(run.first>input.indices.size()||run.count>input.indices.size()-run.first)return {};
            for(auto i:input.indices.subspan(run.first,run.count)){
                if(i>=seen.size())return {};
                if(seen[i])continue;
                seen[i]=true;
                Key key{};
                auto w=input.weights.data()+size_t(i)*input.stride+lanes;
                unsigned n=0;
                for(unsigned j=0;j<lanes;++j)if(w[j])key.weights[n++]=w[j];
                if(n<3)continue;
                std::sort(key.weights.begin(),key.weights.begin()+n);
                if(std::adjacent_find(key.weights.begin(),key.weights.begin()+n)!=key.weights.begin()+n)continue;
                for(unsigned j=0;j<3;++j){
                    double value=double(input.points[i][j])*100;
                    if(!std::isfinite(value)||std::abs(value)>2147483646.)return {};
                    key.point[j]=static_cast<int32_t>(std::nearbyint(value));
                }
                key.amount=key.weights.front();
                tokens.push_back(key);
            }
        }
        std::sort(tokens.begin(),tokens.end());
        tokens.erase(std::unique(tokens.begin(),tokens.end()),tokens.end());
        size_t best=0;
        const Entry* winner=nullptr;
        unsigned kinds=0,ties=0;
        for(const auto& e:loaded_){
            auto it=e.base->anchors.begin();
            size_t hits=0;
            for(auto& key:tokens){
                while(it!=e.base->anchors.end()&&it->key<key)++it;
                if(it==e.base->anchors.end())break;
                if(it->key==key)++hits;
            }
            if(hits>best){best=hits;winner=&e;kinds=1u<<e.kind;ties=1;}
            else if(hits==best){
                kinds|=1u<<e.kind;
                if(++ties!=2||kinds!=3)winner=nullptr;
                else if(!e.kind)winner=&e;
            }
        }
        return best>=3&&winner?winner->base:nullptr;
    }
};
}
