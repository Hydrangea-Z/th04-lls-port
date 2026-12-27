#include "configuration.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace th04::portable::configuration {
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
Options first(const Bytes& bytes) {
    require(bytes.size()>=10,"incomplete TH04 configuration record");
    Options options{};std::copy_n(bytes.begin(),6,options.begin());return options;
}
}
std::uint8_t checksum(const Options& options) {
    unsigned sum=0;for(auto v:options)sum+=v;return std::uint8_t(sum);
}
Result load(const Bytes& bytes) {
    Result result;result.file=bytes;result.options=first(bytes);
    result.operations={{IO::open,0},{IO::read,10,10,Bytes(bytes.begin(),bytes.begin()+10)},{IO::close}};
    auto& o=result.options;
    if(o[1]>6 || !o[1])o[1]=3;
    if(o[2]>2)o[2]=2;
    if(o[3]>=3)o[3]=0;
    if(o[4]>=3)o[4]=0;
    return result;
}
Result save(const Bytes& bytes,const Options& options,bool exiting) {
    Result result;result.file=bytes;result.options=options;
    result.operations={{IO::open,1},{IO::seek,0}};
    if(result.file.size()<10)result.file.resize(10);
    std::copy(options.begin(),options.end(),result.file.begin());
    if(exiting) {
        std::fill(result.file.begin()+6,result.file.begin()+9,0);
        result.file[9]=checksum(options);
        result.operations.push_back({IO::write,10,10,Bytes(result.file.begin(),result.file.begin()+10)});
    } else {
        result.operations.push_back({IO::write,6,6,Bytes(options.begin(),options.end())});
        result.operations.push_back({IO::seek,9});
        result.file[9]=checksum(options);
        result.operations.push_back({IO::write,1,1,Bytes{result.file[9]}});
    }
    result.operations.push_back({IO::close});return result;
}
Options encode(const menu::Options& o) {return {o.rank,o.lives,o.bombs,o.bgm_mode,o.se_mode,std::uint8_t(o.turbo)};}
menu::Options decode(const Options& o) {
    return {o[0],o[1],o[2],o[3],o[4],o[5]!=0};
}
namespace {
void write_visual(const fs::path& path,const menu::VisualOptions& v) {
    const auto text="TH04VIS7\nMoreInfo="+std::to_string(v.more_info)+
        "\n# Hitboxes: 0=Off, 1=On Focus, 2=All"
        "\nHitboxes="+std::to_string(unsigned(v.hitboxes))+
        "\nHitboxCenterDot="+std::to_string(v.hitbox_center_dot)+
        "\nDisplay="+std::to_string(unsigned(v.display))+
        "\nShowGraze="+std::to_string(v.show_graze)+
        "\nStageIntro="+std::to_string(v.show_stage_intro)+
        "\nVSync="+std::to_string(v.vsync)+
        "\nSmoothMotion="+std::to_string(v.smooth_motion)+
        "\nEnhancedInput="+std::to_string(v.enhanced_input)+
        "\n# Show advanced counters in Practice Setup"
        "\nPracticeAdvanced="+std::to_string(v.practice_advanced)+"\n";
    HostStore::commit_file(path,Bytes(text.begin(),text.end()));
}
void read_visual(std::istream& input,menu::VisualOptions& v) {
    std::string line;
    while(std::getline(input,line)) {
        if(!line.empty() && line.back()=='\r')line.pop_back();
        const auto pos=line.find('=');
        if(pos==std::string::npos || pos+2!=line.size())continue;
        const auto key=line.substr(0,pos);
        const int n=line.back()-'0';
        if(n<0 || n>2)continue;
        if(key=="Hitboxes")v.hitboxes=menu::Hitboxes(n);
        else if(key=="Display")v.display=menu::Display(n);
        else if(n>1)continue;
        else if(key=="MoreInfo")v.more_info=n;
        else if(key=="ShowGraze")v.show_graze=n;
        else if(key=="StageIntro")v.show_stage_intro=n;
        else if(key=="VSync")v.vsync=n;
        else if(key=="SmoothMotion")v.smooth_motion=n;
        else if(key=="EnhancedInput")v.enhanced_input=n;
        else if(key=="HitboxCenterDot")v.hitbox_center_dot=n;
        else if(key=="PracticeAdvanced")v.practice_advanced=n;
    }
}
}
HostStore::HostStore(fs::path directory):path_(std::move(directory)/"MIKO.CFG") {
    if(fs::exists(path_)) {
        std::ifstream input(path_,std::ios::binary);require(bool(input),"cannot read native configuration");
        bytes_={std::istreambuf_iterator<char>(input),{}};require(!input.bad(),"native configuration read failed");
    }
    // Host repair defines the missing-file checksum and rejects unsafe typed
    // values. RankFF retains the original request for OP's first setup scene.
    bool valid=bytes_.size()>=10;
    if(valid) {const auto o=first(bytes_);valid=checksum(o)==bytes_[9] && (o[0]<4 || o[0]==255) && o[5]<2;}
    if(!valid) {
        const auto replacement=configuration::save({},Options{255,3,2,1,1,1},true).file;
        commit(replacement);bytes_=replacement;repaired_=true;
    }
    auto raw=configuration::load(bytes_).options;setup_required_=raw[0]==255;
    // A typed menu cannot index rankFF. The pending scene owns it until both
    // selections finish; ordinary menu/MAIN input is blocked by that owner.
    if(setup_required_)raw[0]=1;
    options_=decode(raw);
    std::ifstream language(path_.parent_path()/"menu-language.txt",std::ios::binary);
    std::string value;
    if(language && std::getline(language,value) && value=="en" && language.peek()==std::char_traits<char>::eof())
        language_=menu::Language::english;
    const auto file=path_.parent_path()/"visual-options.txt";
    if(!fs::exists(file)) {
        write_visual(file,visual_);
        return;
    }
    std::ifstream visual(file);
    if(!(visual>>value))return;
    if(value=="TH04VIS7") {
        read_visual(visual,visual_);
        return;
    }
    // Old writers omitted trailing disabled settings. Use the new defaults
    // for absent fields and honor every explicitly stored value.
    if(value.size()!=8 || value.compare(0,7,"TH04VIS")!=0 || value.back()<'1' || value.back()>'6')return;
    unsigned fields[]={0,0,0,visual_.show_graze,visual_.show_stage_intro,visual_.vsync,
        visual_.smooth_motion,visual_.enhanced_input};
    const unsigned count=unsigned(value.back()-'1')+3;
    for(unsigned i=0;i<count;++i)
        if(!(visual>>fields[i]) || fields[i]>(i==1 || i==2 ? 2u : 1u))return;
    visual>>std::ws;
    if(!visual.eof() || visual.bad())return;
    visual.close();
    visual_={fields[0]!=0,menu::Hitboxes(fields[1]),menu::Display(fields[2]),fields[3]!=0,
        fields[4]!=0,fields[5]!=0,fields[6]!=0,fields[7]!=0};
    write_visual(file,visual_);
}
void HostStore::save_visual(menu::VisualOptions options) {
    if(options==visual_)return;
    write_visual(path_.parent_path()/"visual-options.txt",options);
    visual_=options;
}
void HostStore::save_language(menu::Language language) {
    if(language==language_)return;
    commit_file(path_.parent_path()/"menu-language.txt",{std::uint8_t(language==menu::Language::english?'e':'j'),std::uint8_t(language==menu::Language::english?'n':'a'),'\n'});
    language_=language;
}
void HostStore::complete_setup(std::uint8_t bgm,std::uint8_t se) {
    require(setup_required_ && bgm<3 && se<3,"invalid native setup completion");
    options_.rank=1;options_.bgm_mode=bgm;options_.se_mode=se;setup_required_=false;
}
void HostStore::save(const menu::Options& options,bool exiting) {
    auto raw=encode(options);if(setup_required_)raw[0]=255;
    const auto next=configuration::save(bytes_,raw,exiting);
    commit(next.file);bytes_=next.file;options_=options;
}
void HostStore::commit(const Bytes& bytes) {
    commit_file(path_,bytes);
    ++commits_;
}
void HostStore::commit_file(const fs::path& path,const Bytes& bytes) {
    fs::create_directories(path.parent_path());
    fs::path temporary;const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
    for(unsigned attempt=0;attempt<100;++attempt) {
        auto p=path.parent_path()/(".config-pending-"+std::to_string(stamp)+"-"+std::to_string(attempt));
        if(fs::create_directory(p)) {temporary=std::move(p);break;}
    }
    require(!temporary.empty(),"cannot reserve native configuration temporary directory");
    const auto data=temporary/"config";
    try {
        std::ofstream output(data,std::ios::binary);require(bool(output),"cannot create native configuration temporary file");
        output.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        output.flush();require(bool(output),"cannot write native configuration temporary file");
        output.close();require(bool(output),"cannot close native configuration temporary file");
#ifdef _WIN32
        if(!MoveFileExW(data.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("cannot replace native configuration file (Win32 error "+std::to_string(GetLastError())+")");
#else
        fs::rename(data,path);
#endif
        fs::remove(temporary);
    } catch(...) {
        std::error_code ignored;fs::remove(data,ignored);fs::remove(temporary,ignored);throw;
    }
}
}
