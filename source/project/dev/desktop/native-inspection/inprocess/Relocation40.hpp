#pragma once
#include "Relocation40Data.hpp"

namespace wuwa_reloc40 {
// Only the ranges and references audited in the CN 4.0 baseline participate.
inline unsigned group(uint32_t rva) {
    constexpr uint32_t starts[]{0x13eeaf0,0x360a180,0x4b6dd90,0x7b1c000,0x874c710,0x874c810,0x9cb3000};
    return static_cast<unsigned>(std::upper_bound(std::begin(starts),std::end(starts),rva)-starts);
}

inline bool locate(const wuwa_portable::Image& image, const Anchor& anchor, int32_t& shift) {
    constexpr uint32_t window=0x40000;
    if (anchor.rva+window+24>image.size) return false;
    bool found=false;
    for (uint32_t at=anchor.rva-window; at<=anchor.rva+window; ++at) {
        uint64_t hash=14695981039346656037ULL;
        for (unsigned i=0;i<24;++i) hash=(hash^image.bytes[at+i])*1099511628211ULL;
        if (hash!=anchor.hash) continue;
        if (found) return false;
        found=true;
        shift=static_cast<int32_t>(at)-static_cast<int32_t>(anchor.rva);
    }
    return found;
}

inline bool prepare(const wuwa_portable::Image& image,const std::string& identity) {
    using namespace wuwa_cn40_data;
    if (image.sections.size()<3 || !image.sections[0].executable || !image.sections[1].readonly ||
        image.sections[2].executable || image.sections[2].readonly) return false;
    std::array<int32_t,8> shifts{};
    shifts[4]=static_cast<int32_t>(image.sections[1].begin)-0x7b1c000;
    shifts[7]=static_cast<int32_t>(image.sections[2].begin)-0x9cb3000;
    for (const auto& anchor:anchors) {
        if (!locate(image,anchor,shifts[anchor.group])) {
            wuwa_update38::last_contract_miss+=";cn40_anchor_"+std::to_string(anchor.group);
            return false;
        }
    }
    auto move_rva=[&](uint32_t rva) -> uint32_t { return rva+shifts[group(rva)]; };
    // Restore relative displacements and absolute table entries in a scratch copy.
    // No bytes are masked out. A changed target must fail the original digest.
    for (const auto& block:blocks) {
        const auto at=move_rva(block.rva);
        const auto source=group(block.rva);
        if (!wuwa_update38::covers_readable(image,at,block.size) || image.executable(at)!=(source<4)) return false;
        std::vector<unsigned char> bytes(image.bytes.begin()+at,image.bytes.begin()+at+block.size);
        for (unsigned j=block.first;j<block.end;++j) {
            const auto field=fields[j];
            auto value=image.get<uint32_t>(at+field.offset);
            value-=shifts[field.target];
            if (source<4) value+=shifts[source];
            std::memcpy(bytes.data()+field.offset,&value,sizeof(value));
        }
        capture::Hash digest;
        digest.add(bytes.data(),bytes.size());
        if (digest.finish()!=block.sha256) {
            wuwa_update38::last_contract_miss+=";cn40_block_"+std::to_string(block.rva);
            return false;
        }
    }
    auto mapped=std::to_array(addresses);
    for (auto& row:mapped) {
        row.rva=move_rva(row.rva);
        if (row.rva>=image.sections[2].end) return false;
    }
    auto relocated_code=std::to_array(code);
    for (auto& row:relocated_code) row.rva=move_rva(row.rva);
    auto relocated_fingerprints=std::to_array(fingerprints);
    std::array<std::string,std::size(fingerprints)> hashes;
    for (size_t i=0;i<hashes.size();++i) {
        auto& row=relocated_fingerprints[i];
        row.rva=move_rva(row.rva);
        capture::Hash hash;
        hash.add(image.bytes.data()+row.rva,row.size);
        hashes[i]=hash.finish();
        row.sha256=hashes[i].c_str();
    }
    const wuwa_update38::Profile profile{wuwa_client::cn40_hash,image.size,image.timestamp,
        move_rva(root_motion_rva),move_rva(0x8aed8e0),mapped,relocated_code,relocated_fingerprints};
    if (!wuwa_update38::valid_addresses(image,profile)) return false;
    wuwa_update38::commit_profile(image,profile,identity,true);
    return true;
}
}

