#pragma once
#include <map>
namespace wuwa_independent::alignment {
using Vec=std::array<double,3>;
struct Pair {Vec p,q;};
struct Fit {Vec scale{},offset{};};
inline double median(std::vector<double>& a){
    std::sort(a.begin(),a.end());
    return (a[a.size()/2]+a[(a.size()-1)/2])*.5;
}
inline double error(const Vec& a,const Vec& b){
    return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
}
inline bool estimate(const std::vector<Pair>& region,Fit& fit){
    if(region.size()<40)return false;
    for(int j=0;j<3;++j){
        std::vector<std::pair<double,double>> values;
        for(size_t i=0;i<region.size();i++)if(i%4)values.emplace_back(region[i].p[j],region[i].q[j]);
        std::sort(values.begin(),values.end());
        const auto half=values.size()/2;
        std::vector<double> slopes,offsets;
        for(size_t i=half;i<values.size();i++){
            auto [x,y]=values[i-half];auto [u,v]=values[i];
            if(u-x>1)slopes.push_back((v-y)/(u-x));
        }
        if(slopes.size()<8)return false;
        double k=median(slopes);
        if(std::abs(k-1)<.001)k=1;
        for(auto [x,y]:values)offsets.push_back(y-k*x);
        double t=median(offsets);
        if(std::abs(k-1)>.04||std::abs(t)>2)return false;
        fit.scale[j]=k;fit.offset[j]=std::abs(t)<.003?0:t;
    }
    size_t ok=0;
    for(size_t i=0;i<region.size();i+=4){
        Vec v{};
        for(int j=0;j<3;j++)v[j]=fit.scale[j]*region[i].p[j]+fit.offset[j];
        ok+=error(v,region[i].q)<.025;
    }
    return ok*10>=9*((region.size()+3)/4);
}
inline std::vector<Point> correct(const Base& base,std::span<const Point> points,std::span<const Key> keys){
    const double neck=base.neck[2],head=base.head[2];
    if(head<=neck)return {};
    struct Entry{std::array<int32_t,3> p;Point q{};bool found{},ambiguous{};};
    std::map<std::array<uint8_t,8>,Entry> table;
    for(const auto& a:base.anchors){
        if(!a.key.weights[2])continue;
        auto& v=table.try_emplace(a.key.weights,Entry{a.key.point}).first->second;
        if(v.p!=a.key.point)v.ambiguous=true;
    }
    for(size_t i=0;i<points.size();i++){
        if(!keys[i].weights[2])continue;
        auto it=table.find(keys[i].weights);
        if(it==table.end())continue;
        auto& v=it->second;
        if(v.found&&v.q!=points[i])v.ambiguous=true;
        v.q=points[i];v.found=true;
    }
    std::vector<Pair> pairs,lower,upper;
    for(const auto& item:table){
        const auto& v=item.second;
        if(!v.found||v.ambiguous)continue;
        Pair a{};
        for(int j=0;j<3;j++){a.p[j]=v.p[j]/100.;a.q[j]=v.q[j];}
        if(error(a.p,a.q)>2)continue;
        pairs.push_back(a);
        if(a.p[2]<=neck)lower.push_back(a);
        if(a.p[2]>=head)upper.push_back(a);
    }
    Fit low,high;
    if(!estimate(lower,low)||!estimate(upper,high))return {};
    if(low.scale==Vec{1,1,1}&&high.scale==low.scale&&low.offset==Vec{}&&high.offset==Vec{})return {};
    auto invert=[&](Vec q){
        Vec p=q;
        for(int step=0;step<6;step++){
            const double t=std::clamp((p[2]-neck)/(head-neck),0.,1.);
            for(int j=0;j<3;j++)p[j]=(q[j]-(1-t)*low.offset[j]-t*high.offset[j])/
                ((1-t)*low.scale[j]+t*high.scale[j]);
        }
        return p;
    };
    size_t good=0;
    for(auto& a:pairs)good+=error(invert(a.q),a.p)<.025;
    if(good*100<95*pairs.size())return {};
    std::vector<Point> out;out.reserve(points.size());
    for(auto q:points){
        auto p=invert({q[0],q[1],q[2]});
        out.push_back({float(p[0]),float(p[1]),float(p[2])});
    }
    return out;
}
}
