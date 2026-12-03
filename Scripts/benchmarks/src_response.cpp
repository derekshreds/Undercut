// Build with: c++ -O3 -std=c++17 src_response.cpp ../../Source/Engine/ResamplingKernel.cpp -o src_response
#include "../../Source/Engine/ResamplingKernel.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
constexpr double pi=3.14159265358979323846;
double db(double amplitude){return 20.*std::log10(std::max(1.e-15,amplitude));}
void measure(double source,double target){
    studio::ResamplingKernel kernel(source,target);
    const int n=kernel.length();std::vector<float> a(n),b(n);
    const double nyquist=.5*std::min(source,target);
    double ripple=0, rejection=0, complexError=0;
    for(int k=0;k<=1000;++k){
        const double hz=k*(.5*source)/1000.;
        if(hz>.92*nyquist && hz<nyquist)continue;
        const auto omega=2*pi*hz/source;
        for(int i=0;i<n;++i){
            const auto theta=omega*(i-(n/2-1));
            a[i]=float(std::sin(theta));b[i]=float(std::cos(theta));
        }
        for(double f:{0.,.10521,.25,.50313,.75,.95}){
            const double x=kernel.read(a.data(),n,0,f),y=kernel.read(b.data(),n,0,f);
            auto mag=std::hypot(x,y);
            if(hz<=.92*nyquist){
                ripple=std::max(ripple,std::abs(db(mag)));
                complexError=std::max(complexError,std::hypot(x-std::sin(omega*f),y-std::cos(omega*f)));
            } else if(target<source)rejection=std::max(rejection,mag);
        }
    }
    std::printf("%.0f,%.0f,%d,%.8f,%.2f,",source,target,n,ripple,db(complexError));
    if(target<source)std::printf("%.2f\n",db(rejection));else std::puts("n/a");
}
}
int main(){
    std::puts("source_hz,destination_hz,taps,max_passband_delta_db,max_passband_complex_error_db,max_stopband_db");
    for(auto pair:std::array<std::pair<double,double>,6>{{{44100,48000},{48000,44100},{96000,48000},{192000,48000},{192000,44100},{48000,96000}}})
        measure(pair.first,pair.second);
}
