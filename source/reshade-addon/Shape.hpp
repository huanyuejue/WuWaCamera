#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>
#include <vector>
#include <cstdint>
namespace wuwa_shape {
using namespace std;
constexpr int D=56;
using X=array<float,D>;
using P=array<float,3>;
using W=array<uint8_t,16>;
struct Stats{
    double count{},mass{},peak{},rigid{},high{},middle{},low{},nearby{};
    double sx{},sy{},sz{},xx{},yy{},zz{},radius{},farAway{},above{};
    double minz=1e6,maxz=-1e6,miny=1e6,maxy=-1e6,minx=1e6,maxx=-1e6;
    void add(P p,double w){
        auto [x,y,z]=p;
        const double r=hypot(x,y);
        ++count;mass+=w;peak=max(peak,w);rigid+=w==1;
        sx+=w*abs(x);sy+=w*y;sz+=w*z;xx+=w*x*x;yy+=w*y*y;zz+=w*z*z;
        radius+=r*w;farAway+=w*(r>18);above+=w*(z>5&&r<16);
        high+=w*(z>5);middle+=w*(z>=-4&&z<=5);low+=w*(z< -15);
        nearby+=w*(r<10&&z> -4);
        minz=min<double>(minz,z);maxz=max<double>(maxz,z);
        minx=min<double>(minx,x);maxx=max<double>(maxx,x);
        miny=min<double>(miny,y);maxy=max<double>(maxy,y);
    }
};
inline int features(const P* p,const W* w,int nv,const uint32_t* ids,int ni,const float* geo,X* out){
    vector<int> parent(nv);
    iota(parent.begin(),parent.end(),0);
    auto root=[&](int i){
        while(i!=parent[i]){parent[i]=parent[parent[i]];i=parent[i];}
        return i;
    };
    if(ni%3)return -1;
    for(int t=0;t<ni;t+=3){
        for(int k=0;k<3;k++)if(ids[t+k]>=unsigned(nv))return -1;
        for(int k=1;k<3;k++)parent[root(ids[t+k])]=root(ids[t]);
    }
    struct Piece{double top=-1e6,low=1e6,nearHead=0,above=0,body=0,n=0;};
    vector<Piece> pieces(nv);
    vector<bool> visited(nv);
    for(int t=0;t<ni;t++){
        auto i=ids[t];if(visited[i])continue;visited[i]=true;
        auto& c=pieces[root(i)];
        double h=p[i][2]-geo[2],r=hypot(p[i][0]-geo[0],p[i][1]-geo[1]);
        c.top=max(c.top,h);c.low=min(c.low,h);c.n++;
        c.nearHead+=h>3&&r<13;c.above+=h>5;c.body+=h< -20;
    }
    array<array<double,10>,256> reach{};
    vector<Stats> slots(256);
    vector<array<float,256>> edges(256);
    Stats all;
    vector<bool> seen(nv);
    for(int t=0;t<ni;t++){
        auto i=ids[t];if(i>=unsigned(nv))return -1;
        if(seen[i])continue;
        seen[i]=true;
        P a{};for(int j=0;j<3;j++)a[j]=p[i][j]-geo[j];
        all.add(a,1.);
        for(int j=0;j<8;j++)if(w[i][j+8]){
            auto id=w[i][j];double weight=w[i][j+8]/255.;
            slots[id].add(a,weight);
            auto& c=pieces[root(i)];
            double v[]={c.top,c.low,c.top-c.low,c.nearHead/c.n,c.above/c.n,c.body/c.n,
                double(c.nearHead>0),double(c.body>0),log1p(c.n),c.top-a[2]};
            for(int q=0;q<10;q++)reach[id][q]+=weight*v[q];
            for(int k=0;k<8;k++)if(k!=j&&w[i][k+8])
                edges[id][w[i][k]]+=float(weight*w[i][k+8]/255.);
        }
    }
    int total=0;for(auto& s:slots)total+=s.count>0;
    for(int j=0;j<256;j++){
        auto& s=slots[j];if(!s.count)continue;
        double m=s.mass,x=s.sx/m,y=s.sy/m,z=s.sz/m;
        double count=0,em=0,ez=0,ey=0,ex=0,eh=0,top=-1e6,bottom=1e6;
        for(int k=0;k<256;k++)if(edges[j][k]>0){
            auto& n=slots[k];double q=edges[j][k];
            double h=n.sz/n.mass;
            count++;em+=q;ez+=q*h;ey+=q*n.sy/n.mass;ex+=q*n.sx/n.mass;eh+=q*(h>5);
            top=max(top,h);bottom=min(bottom,h);
        }
        if(!em){top=bottom=z;em=1;}
        array<int,256> dist;dist.fill(-1);dist[j]=0;
        vector<int> queue{j};
        double high=z,low=z,maxNear=0,maxBody=0;
        int headSteps=16,bodySteps=16;
        for(size_t i=0;i<queue.size();i++){
            int a=queue[i];auto& n=slots[a];
            high=max(high,n.sz/n.mass);low=min(low,n.sz/n.mass);
            maxNear=max(maxNear,n.above/n.mass);maxBody=max(maxBody,n.low/n.mass);
            if(n.above/n.mass>.5)headSteps=min(headSteps,dist[a]);
            if(n.low/n.mass>.5)bodySteps=min(bodySteps,dist[a]);
            for(int k=0;k<256;k++)if(dist[k]<0&&edges[a][k]>.01*min(n.mass,slots[k].mass)){
                dist[k]=dist[a]+1;queue.push_back(k);
            }
        }
        auto& r=reach[j];
        double f[]={log1p(s.count),log1p(m),s.peak,m/s.count,s.rigid/s.count,x,y,z,
          sqrt(max(0.,s.xx/m-x*x)),sqrt(max(0.,s.yy/m-y*y)),sqrt(max(0.,s.zz/m-z*z)),
          s.minz,s.maxz,s.maxz-s.minz,s.miny,s.maxy,s.maxx-s.minx,s.radius/m,
          s.farAway/m,s.above/m,s.high/m,s.middle/m,s.low/m,s.nearby/m,
          count,ez/em,ey/em,ex/em,eh/em,top,bottom,
          double(total),all.maxz,all.minz,all.high/all.mass,all.nearby/all.mass,
          m/all.mass,s.count/all.count,s.maxz-all.maxz,s.minz-all.minz,
          r[0]/m,r[1]/m,r[2]/m,r[3]/m,r[4]/m,r[5]/m,r[6]/m,r[7]/m,r[8]/m,r[9]/m,
          high,low,maxNear,maxBody,double(headSteps),double(bodySteps)};
        static_assert(sizeof(f)/sizeof(double)==D);
        for(int k=0;k<D;++k)out[j][k]=static_cast<float>(f[k]);
    }
    return total;
}
using Votes=array<int,5>;
struct Node{int col=-1,left=0,right=0,label=0;float split=0;};
struct Forest{
    mt19937 gen{20261228};
    vector<vector<Node>> trees;
    const X* data=nullptr;
    const int* labels=nullptr;
    double score(const Votes& n,int size){
        return inner_product(n.begin(),n.end(),n.begin(),0.)/size;
    }
    int grow(vector<Node>& nodes,vector<int>& rows,int depth){
        int id=int(nodes.size());nodes.emplace_back();Votes counts{};
        for(int i:rows)++counts[labels[i]];
        int n=int(rows.size());
        auto best=max_element(counts.begin(),counts.end());
        nodes[id].label=int(best-counts.begin());
        if(*best==n||n<4||depth>20)return id;
        double value=score(counts,n);
        for(int k=0;k<14;k++){
            int d=gen()%D;
            float split=data[rows[gen()%n]][d];
            Votes l{},r=counts;int nl=0;
            for(int i:rows)if(data[i][d]<split){++l[labels[i]];--r[labels[i]];++nl;}
            if(!nl||nl==n)continue;
            auto s=score(l,nl)+score(r,n-nl);
            if(s>value){value=s;nodes[id].col=d;nodes[id].split=split;}
        }
        int d=nodes[id].col;if(d<0)return id;
        vector<int> l,r;
        for(int i:rows)(data[i][d]<nodes[id].split?l:r).push_back(i);
        nodes[id].left=grow(nodes,l,depth+1);
        nodes[id].right=grow(nodes,r,depth+1);
        return id;
    }
};
inline void train(Forest& forest,const X* data,const int* labels,int n){
    forest.trees.clear();forest.data=data;forest.labels=labels;forest.gen.seed(20261228);
    for(int t=0;t<80;t++){
        vector<int> rows(n);for(int& i:rows)i=forest.gen()%n;
        forest.trees.emplace_back();forest.grow(forest.trees.back(),rows,0);
    }
    forest.data=nullptr;forest.labels=nullptr;
}
inline void predict(const Forest& forest,const X* x,Votes* votes){
    for(int i=0;i<256;i++)if(x[i][0]>0)for(auto& tree:forest.trees){
        int j=0;
        while(tree[j].col>=0){
            auto& n=tree[j];j=x[i][n.col]<n.split?n.left:n.right;
        }
        ++votes[i][tree[j].label];
    }
}
}
