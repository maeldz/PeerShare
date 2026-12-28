// C++20/macOS — runs the actual transfer engine with a deterministic in-process peer transport.
// argv[1]: scratch folder. argv[2]: an exFAT image whose sce_sys/param.json names PPSA00013.
#include "peer_transfer.hpp"
#include "signed_catalog.hpp"
#include "digest.hpp"
#include "downloader_http.hpp"
#include "json_value.hpp"
#include "json_writer.hpp"
#include <algorithm>
#include <cstdio>
#include <vector>
#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
using namespace prospero;
namespace fs=std::filesystem;
static std::atomic<bool> pause_next{false}, corrupt{false}, no_space{false};
static std::atomic<int> chunks{0}, hide_games{0};
static std::atomic<uint64_t> first_offset{0};
static std::mutex hosts_mu;
static std::vector<std::string> chunk_hosts;  // the host of every catalog chunk served
static std::string forged, games_json;
static std::map<std::string,std::string> github; // path under https://catalog.test/ -> body, standing in for the repository
static std::mutex install_mu;
static std::vector<std::string> installed_packages;
namespace prospero {
void InstallCrashStack() {}
bool IsKernelUnsafePath(const std::string &p) { return p.starts_with("/dev"); }
bool IsProtectedNativeRoot(const std::string &) { return false; }
bool CheckFreeSpaceAtDirectory(const std::string &,uint64_t,uint64_t *free,std::string *) { *free=1ULL<<40;return !no_space; }
static std::string Param(const std::string &url,const std::string &key) {
    auto at=url.find(key+"="); if(at==std::string::npos) return ""; at+=key.size()+1; return url.substr(at,url.find('&',at)-at);
}
// Stands in for the sender's HTTP server: the same process answers as the other console.
bool DlStream(const std::string &url,const std::vector<DlHeader> &,const DlSink &sink,const std::function<bool()> &cancel,DlResponse *response,bool follow_redirects) {
    assert(!follow_redirects||url.starts_with("https://"));
    if(cancel())return false;
    if(url.starts_with("https://catalog.test/")) {
        auto it=github.find(url.substr(21)); response->status=it==github.end()?404:200;
        return it!=github.end()&&sink(reinterpret_cast<const unsigned char *>(it->second.data()),it->second.size());
    }
    // Hosts for the multi-source test: 10.9.9.9 never answers, 127.0.0.3 answers the manifest but fails every chunk.
    const auto host=url.substr(7,url.find(':',7)-7);
    if(host=="10.9.9.9") return false;
    if(url.find("/catalog/chunk?")!=std::string::npos) {
        if(host=="127.0.0.3") return false;
        std::lock_guard<std::mutex> lock(hosts_mu); chunk_hosts.push_back(host);
    }
    PeerReply reply;
    if(url.ends_with("/api/peer/catalog")) reply=PeerCatalog();
    else if(url.find("/catalog/manifest?")!=std::string::npos) reply=PeerCatalogManifest(Param(url,"title"));
    else if(url.find("/catalog/chunk?")!=std::string::npos&&std::stoull(Param(url,"offset"))&&pause_next.exchange(false)) { std::string error;PeerControl("pause",&error);return false; }
    else if(url.find("/catalog/chunk?")!=std::string::npos) reply=PeerCatalogChunk(Param(url,"title"),std::stoull(Param(url,"index")),std::stoull(Param(url,"offset")));
    else if(url.find("/manifest?")!=std::string::npos) reply=forged.empty()?PeerManifest(Param(url,"code")):PeerReply{200,forged};
    else {
        auto index=std::stoull(Param(url,"index"));auto offset=std::stoull(Param(url,"offset"));
        if(chunks++==0)first_offset=offset;
        if(offset && pause_next.exchange(false)) { std::string error;PeerControl("pause",&error);return false; }
        reply=PeerChunk(Param(url,"code"),index,offset);
        if(corrupt.exchange(false)&&!reply.body.empty())reply.body[0]^=1;
    }
    response->status=reply.status;
    return (reply.status==200||reply.status==202)&&sink(reinterpret_cast<const unsigned char *>(reply.body.data()),reply.body.size());
}
// Stands in for ShadowMount+'s API. hide_games makes the next N game lists empty, so the "receiving"
// console does not see the titles the same process serves as the "sending" console.
bool DlRequest(const std::string &method,const std::string &url,const std::vector<DlHeader> &,const std::string &body,const std::string &,DlResponse *out) {
    assert(method=="POST");
    if(url.ends_with("/api/v1/games")) {
        out->status=200; out->body=hide_games>0&&hide_games-->0?"{\"games\":[]}":games_json; return true;
    }
    if(url.ends_with("/api/v1/packages/install")) {
        JsonValue j; assert(JsonValue::Parse(body,&j)); std::lock_guard<std::mutex> lock(install_mu); installed_packages.push_back(j.GetString("path"));
        out->status=200; out->body="{\"status\":0}"; return true;
    }
    out->error="unexpected"; return false;
}
}
static JsonValue status() { JsonValue j;assert(JsonValue::Parse(PeerStatus(),&j));return j; }
static JsonValue wait(const std::string &kind,const std::string &state) {
    for(int i=0;i<2000;i++) { auto s=status();if(s.Get(kind).GetString("state")==state)return s.Get(kind);std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    std::cerr<<PeerStatus()<<" expected "<<state<<'\n';std::abort();
}
static void write_file(const fs::path &p,const std::string &s) { std::ofstream f(p,std::ios::binary);f<<s;assert(f.good()); }
static std::string read_file(const fs::path &p) { std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}}; }
static std::string param_json(const std::string &id,const std::string &name) {
    return "{\"titleId\":\""+id+"\",\"localizedParameters\":{\"defaultLanguage\":\"en-US\",\"en-US\":{\"titleName\":\""+name+"\"}}}";
}
// The smallest package header the engine reads: CNT magic and a content ID at 0x40.
static std::string pkg(const std::string &id,char fill) {
    std::string p(64*1024+7,fill); p.replace(0,4,"\x7F""CNT"); std::string content="UP9000-"+id+"_00-PEERSHARETEST000";
    p.replace(0x40,content.size(),content); p[0x40+content.size()]='\0'; return p;
}
static std::vector<std::string> ManifestPaths(const std::string &manifest) {
    JsonValue m; assert(JsonValue::Parse(manifest,&m)); std::vector<std::string> out;
    for(const auto &e:m.Get("entries").items()) out.push_back(e.GetString("path")); return out;
}
// Signs a catalog list with tools/catalog's fingerprint code (tests/catalog_sign.py); returns the public key.
static std::string Sign(const std::string &seed,int seq,const fs::path &out,const std::string &args="") {
    auto cmd="python3 -I '"+std::string(PEER_TEST_DIR)+"/catalog_sign.py' "+seed+" "+std::to_string(seq)+" '"+out.string()+"' "+args;
    FILE *p=popen(cmd.c_str(),"r"); assert(p); char buf[129]{}; auto n=fread(buf,1,128,p); assert(pclose(p)==0&&n>=64); return std::string(buf,64);
}
// The catalog the test consoles trust: every Publish() signs a newer list with key D and accepts it,
// as if fetched from the repository.
static const std::string seed_d(64,'d');
static int seq_d=0;
static fs::path lists;
static void Publish(const std::string &args) {
    auto out=lists/("d"+std::to_string(++seq_d)+".json"); Sign(seed_d,seq_d,out,args);
    std::string error; if(!SignedCatalogAccept(read_file(out),&error)) { std::cerr<<error<<"\n"; std::abort(); }
}
// catalog_sign.py arguments approving a fingerprinted title. A pieces document goes where the
// repository keeps it (catalog/pieces/<content>.json); catalog_sign.py works the content out from it
// with the catalog tool's own code, so a mismatch with this code fails the transfers.
static std::string ApproveFound(const std::string &content,const std::string &scheme,const std::string &doc,uint64_t size,
                                const std::string &title,const std::string &version,const std::string &name) {
    if(scheme=="ps5pkg") return " --approve "+content+" "+std::to_string(size)+" "+title+" '"+version+"' '"+name+"'";
    assert(scheme=="pieces"); auto file=lists/("pieces-"+content+".json"); write_file(file,doc); github["pieces/"+content+".json"]=doc;
    return " --approve-doc '"+file.string()+"' "+title+" '"+version+"' '"+name+"'";
}
static std::map<std::string,std::string> content_of; // title -> content of its last Approve()
static std::string Approve(const fs::path &path,const std::string &title,const std::string &version,const std::string &name) {
    std::string content,scheme,doc,error;
    if(!PeerFingerprintPath(path.string(),title,&content,&scheme,&doc,&error)) { std::cerr<<error<<"\n"; std::abort(); }
    content_of[title]=content;
    return ApproveFound(content,scheme,doc,scheme=="ps5pkg"?fs::file_size(path):0,title,version,name);
}
// A served title as peershare_catalog.py propose sees it: the fingerprint route (LAN only).
struct Found { std::string content, scheme, doc; uint64_t size=0; };
static Found Fingerprinted(const std::string &title) {
    assert(PeerCatalogFingerprint(title,"8.8.8.8").status==403&&PeerCatalogPieces(title,"8.8.8.8").status==403);
    for(int i=0;i<2000;i++) {
        auto r=PeerCatalogFingerprint(title,"192.168.0.9");
        if(r.status==200) {
            JsonValue j; assert(JsonValue::Parse(r.body,&j)&&j.GetString("title")==title);
            Found f{j.GetString("content"),j.GetString("scheme"),"",static_cast<uint64_t>(j.GetInt("size"))};
            auto pieces=PeerCatalogPieces(title,"192.168.0.9");
            if(f.scheme=="pieces") { assert(pieces.status==200); f.doc=pieces.body; } else assert(pieces.status==404);
            return f;
        }
        if(r.status!=202) { std::cerr<<r.body<<"\n"; std::abort(); }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::abort();
}
static bool Contains(const std::vector<std::string> &v,const std::string &s) { return std::find(v.begin(),v.end(),s)!=v.end(); }
static std::string Game(const std::string &id,const std::string &name,const fs::path &path,const std::string &type) {
    return JsonWriter().Str("title_id",id).Str("title_name",name).Str("path",path.string()).Str("source_type",type).Str("version",id=="PPSA00013"?"01.020.000":"").Bool("source_available",true).Done();
}
int main(int argc,char **argv) {
    assert(argc==3);fs::path root=fs::canonical(argv[1]);
    for(auto d:{"state","source","dest","lib","apps","shelf","source/app","source/app/sce_sys","source/app/empty"}) fs::create_directory(root/d);
    std::string large(9*1024*1024+123,'\0');for(size_t i=0;i<large.size();i++)large[i]=static_cast<char>(i*31%251);
    // source/app is a title folder (PPSA00011), source/PPSA00012.pkg a package, loose.txt no title at all.
    write_file(root/"source/app/sce_sys/param.json",param_json("PPSA00011","Folder Game"));
    write_file(root/"source/app/eboot.bin",large);write_file(root/"source/app/zero","");write_file(root/"source/app/ação.txt","hello\n");
    const auto package=pkg("PPSA00012",'p'); write_file(root/"source/PPSA00012.pkg",package); write_file(root/"source/loose.txt","not a game\n");
    PeerSetShadowMountUrl(""); PeerInit((root/"state").string(),(root/"lib").string(),(root/"apps").string());std::string error;
    lists=root/"lists"; fs::create_directory(lists); PeerSetCatalogUrl("https://catalog.test/");
    // No catalog key, or nothing in the catalog: nothing is shared.
    assert(PeerShare((root/"source").string(),&error)); assert(wait("share","failed").GetString("error").find("in the catalog")!=std::string::npos); PeerStopShare();
    auto key_d=Sign(seed_d,1,lists/"probe-d.json"); SignedCatalogSetKeys({key_d}); assert(SignedCatalogEnabled());
    assert(PeerShare((root/"source").string(),&error)); wait("share","failed"); PeerStopShare();
    // The catalog lists both IDs, but with other files: the sender offers them, the receiver compares
    // the files with the catalog and refuses before writing anything.
    Publish("--fake PPSA00011 1 --fake PPSA00012 1");
    assert(PeerShare((root/"source").string(),&error));auto shared=wait("share","ready");auto code=shared.GetString("code");assert(code.size()==32);
    assert(shared.GetInt("included")==2&&shared.GetInt("skipped")==1);
    assert(PeerManifest(std::string(32,'0')).status==403);
    auto manifest=PeerManifest(code);auto paths=ManifestPaths(manifest.body);
    assert(paths.size()==9&&Contains(paths,"source/app/eboot.bin")&&Contains(paths,"source/PPSA00012.pkg")&&!Contains(paths,"source/loose.txt"));
    fs::create_directory(root/"dest0");
    assert(PeerReceive("127.0.0.1",7173,code,(root/"dest0").string(),&error));
    assert(wait("receive","failed").GetString("error").find("not in the catalog")!=std::string::npos&&fs::is_empty(root/"dest0"));
    // The real fingerprints, as peershare_catalog.py propose computes them; the Python tool works out the
    // same content values from the pieces documents.
    const auto both=Approve(root/"source/app","PPSA00011","01.000.000","Folder Game")+Approve(root/"source/PPSA00012.pkg","PPSA00012","","Package Game");
    Publish(both);
    { auto a=SignedCatalogApprovals(); assert(a.size()==2); for(const auto &x:a) assert(x.content==content_of[x.title]); }
    assert(PeerChunk(code,99999,0).status==409);assert(PeerChunk(code,0,0).status==409);
    assert(!PeerReceive("224.0.0.1",7173,code,(root/"dest").string(),&error)&&!PeerReceive("100.64.0.1",7173,code,(root/"dest").string(),&error));
    assert(!PeerReceive("127.0.0.1",7173,"bad",(root/"dest").string(),&error));
    pause_next=true;
    assert(PeerReceive("127.0.0.1",7173,code,(root/"dest").string(),&error));auto paused=wait("receive","paused");assert(paused.GetInt("done")>=4*1024*1024);
    assert(PeerBusy()); // An outgoing share also prevents an automatic power-off.
    // Reloading the persisted descriptor models a backend restart; bytes stay on disk.
    PeerInit((root/"state").string(),(root/"lib").string(),(root/"apps").string());assert(status().Get("receive").GetString("state")=="paused");chunks=0;
    assert(PeerControl("resume",&error));auto done=wait("receive","done");
    fs::path received=done.GetString("folder");assert(read_file(received/"source/app/eboot.bin")==large);assert(fs::is_directory(received/"source/app/empty"));
    assert(fs::file_size(received/"source/app/zero")==0);assert(read_file(received/"source/app/ação.txt")=="hello\n");assert(read_file(received/"source/PPSA00012.pkg")==package);
    chunks=0;assert(PeerControl("resume",&error));wait("receive","done");assert(chunks==0); // Verified complete files are skipped.
    write_file(received/"source/app/eboot.bin",std::string(large.size(),'x'));
    assert(PeerControl("resume",&error));wait("receive","failed");assert(read_file(received/"source/app/eboot.bin")[0]=='x');
    fs::create_directory(root/"dest2");corrupt=true;
    assert(PeerReceive("127.0.0.1",7173,code,(root/"dest2").string(),&error));auto failed=wait("receive","failed");assert(failed.GetString("error").find("does not match the catalog")!=std::string::npos);
    assert(PeerControl("resume",&error));wait("receive","done");
    fs::create_directory(root/"dest3");no_space=true;
    assert(PeerReceive("127.0.0.1",7173,code,(root/"dest3").string(),&error));failed=wait("receive","failed");assert(failed.GetString("error").find("space")!=std::string::npos);no_space=false;
    // Reject traversal before creating anything on disk.
    forged=manifest.body;auto pos=forged.find("source/app/eboot.bin");assert(pos!=std::string::npos);forged.replace(pos,20,"../escaped.bin");
    assert(PeerControl("resume",&error));wait("receive","failed");assert(!fs::exists(root/"escaped.bin"));
    // A package whose header names another title is not saved, even when the catalog lists its files
    // under that title.
    forged=manifest.body;pos=forged.find("\"path\":\"source/PPSA00012.pkg\"");assert(pos!=std::string::npos);
    auto title_at=forged.find("PPSA00012\"",forged.find("\"title\"",pos));forged.replace(title_at,9,"PPSA00011");
    Publish(both+Approve(root/"source/PPSA00012.pkg","PPSA00011","1","Forged"));
    fs::create_directory(root/"dest5");
    assert(PeerReceive("127.0.0.1",7173,code,(root/"dest5").string(),&error));failed=wait("receive","failed");
    assert(failed.GetString("error").find("does not identify as PPSA00011")!=std::string::npos);forged.clear(); Publish(both);
    // A file outside any title is refused before anything is written.
    forged=manifest.body;pos=forged.find("\"title\":\"PPSA00012\"");forged.replace(pos,19,"\"title\":\"\"");
    fs::create_directory(root/"dest6");
    assert(PeerReceive("127.0.0.1",7173,code,(root/"dest6").string(),&error));failed=wait("receive","failed");
    assert(failed.GetString("error").find("belongs to no title")!=std::string::npos&&fs::is_empty(root/"dest6"));forged.clear();
    // Symbolic-link destinations and sources must never be followed.
    fs::create_directory_symlink(root/"dest",root/"destination-link");assert(!PeerReceive("127.0.0.1",7173,code,(root/"destination-link").string(),&error));
    PeerStopShare();assert(PeerManifest(code).status==403);
    fs::create_symlink(root/"source/app/eboot.bin",root/"source/app/link.bin");assert(PeerShare((root/"source").string(),&error));wait("share","failed");PeerStopShare();assert(!PeerBusy());assert(fs::remove(root/"source/app/link.bin"));
    // Only titles the catalog lists are offered, the rest skipped and counted.
    Publish(Approve(root/"source/PPSA00012.pkg","PPSA00012","","Package Game"));
    assert(PeerShare((root/"source").string(),&error));auto partial=wait("share","ready");
    auto partial_paths=ManifestPaths(PeerManifest(partial.GetString("code")).body);
    assert(partial_paths.size()==2&&Contains(partial_paths,"source")&&Contains(partial_paths,"source/PPSA00012.pkg"));
    assert(partial.GetInt("included")==1&&partial.GetInt("skipped")==2);
    PeerStopShare();
    // A selection with nothing in the catalog fails instead of sharing an empty manifest.
    Publish("");
    assert(PeerShare((root/"source").string(),&error));wait("share","failed");PeerStopShare();
    // The receiver refuses a manifest with titles its catalog no longer lists before creating anything.
    Publish(both);
    assert(PeerShare((root/"source").string(),&error));auto full=wait("share","ready");auto full_code=full.GetString("code");
    Publish(Approve(root/"source/PPSA00012.pkg","PPSA00012","","Package Game"));
    fs::create_directory(root/"dest4");
    assert(PeerReceive("127.0.0.1",7173,full_code,(root/"dest4").string(),&error));auto refused=wait("receive","failed");
    assert(refused.GetString("error").find("PPSA00011")!=std::string::npos&&fs::is_empty(root/"dest4"));
    PeerStopShare();assert(!PeerBusy());

    // Catalog: what ShadowMount+ knows, in any format, served without a code.
    fs::copy_file(argv[2],root/"shelf/PPSA00013.exfat");write_file(root/"shelf/app.pkg",package);
    const auto image=read_file(root/"shelf/PPSA00013.exfat");
    games_json="{\"games\":["+Game("PPSA00013","Image Game",root/"shelf/PPSA00013.exfat","image")+","+Game("PPSA00012","Package Game",root/"shelf/app.pkg","pkg")+","
        +Game("PPSA00017","Missing",root/"shelf/missing.exfat","image")+","+Game("PPSA00018","Unlisted",root/"shelf/app.pkg","pkg")+"]}";
    PeerSetShadowMountUrl("http://127.0.0.1:10101");
    const auto f13=Fingerprinted("PPSA00013"); assert(f13.scheme=="pieces"&&f13.size==image.size());
    auto approve13=[&](const std::string &version,const std::string &name){ return ApproveFound(f13.content,f13.scheme,f13.doc,f13.size,"PPSA00013",version,name); };
    Publish(both+approve13("01.020.000","Image Game"));
    JsonValue cat; assert(JsonValue::Parse(PeerCatalog().body,&cat)); assert(cat.Get("titles").items().size()==2);
    assert(cat.Get("titles").items()[0].GetString("title")=="PPSA00013"&&cat.Get("titles").items()[0].GetString("name")=="Image Game");
    assert(cat.Get("titles").items()[0].GetString("format")=="exfat"&&cat.Get("titles").items()[1].GetString("format")=="pkg");
    assert(cat.Get("titles").items()[0].GetString("version")=="01.020.000"&&cat.Get("titles").items()[1].GetString("version").empty());
    assert(PeerCatalogManifest("PPSA00018").status==404&&PeerCatalogManifest("PPSA00017").status==404);
    // Discovery lists titles the receiving console already has, marked installed.
    hide_games=1; JsonValue found; assert(JsonValue::Parse(PeerDiscover({"127.0.0.1"}),&found));
    assert(found.Get("peers").items().size()==1&&found.Get("peers").items()[0].Get("titles").items().size()==2);
    fs::create_directory(root/"apps/PPSA00012");
    hide_games=1; assert(JsonValue::Parse(PeerDiscover({"127.0.0.1"}),&found));
    { auto titles=found.Get("peers").items()[0].Get("titles").items(); assert(titles.size()==2);
      for(const auto &t:titles) assert(t.Get("installed").IsBool()&&t.Get("installed").boolean()==(t.GetString("title")=="PPSA00012"));
      for(const auto &t:titles) assert(t.GetString("version")==(t.GetString("title")=="PPSA00013"?"01.020.000":"")); }
    hide_games=1; assert(!PeerDownload("127.0.0.1",7173,"PPSA00012",&error)&&error.find("already has")!=std::string::npos);
    // An image lands in the library once verified, under its own name, ready for ShadowMount+.
    // The download list: a second title waits while one runs, can leave the queue, and a cancel
    // removes the partial files.
    assert(PeerCatalogIcon("PPSA00013").status==200&&PeerCatalogIcon("PPSA00013").body.starts_with("\x89PNG")&&PeerCatalogIcon("PPSA00018").status==404);
    // The receiver gets the piece list from the repository, and refuses a damaged one.
    fs::remove_all(root/"state/pieces"); github["pieces/"+f13.content+".json"]="{\"format\":1}";
    hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00013",&error)); failed=wait("receive","failed");
    assert(failed.GetString("error").find("piece list")!=std::string::npos&&!fs::exists(root/"lib/PPSA00013.exfat"));
    github["pieces/"+f13.content+".json"]=f13.doc;
    pause_next=true; hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00013",&error,"Image Game",1));
    wait("receive","paused"); assert(!fs::is_empty(root/"state/incoming"));
    hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00011",&error,"Folder Game"));
    assert(!PeerDownload("127.0.0.1",7173,"PPSA00011",&error)&&error.find("queue")!=std::string::npos);
    assert(status().Get("queue").items().size()==1&&status().Get("queue").items()[0].GetString("name")=="Folder Game");
    PeerInit((root/"state").string(),(root/"lib").string(),(root/"apps").string()); // the queue survives a restart
    assert(status().Get("queue").items().size()==1&&status().Get("receive").GetString("name")=="Image Game");
    assert(PeerQueueRemove("PPSA00011")&&!PeerQueueRemove("PPSA00011")&&status().Get("queue").items().empty());
    assert(PeerControl("cancel",&error)&&status().Get("receive").GetString("state")=="cancelled"&&fs::is_empty(root/"state/incoming"));
    assert(status().Get("history").items()[0].GetString("state")=="cancelled"&&!PeerControl("resume",&error));
    hide_games=1; if(!PeerDownload("127.0.0.1",7173,"PPSA00013",&error)){std::cerr<<"DL: "<<error<<"\n";assert(false);}
    auto got=wait("receive","done"); assert(got.GetString("folder")==(root/"lib/PPSA00013.exfat").string());
    assert(read_file(root/"lib/PPSA00013.exfat")==image&&fs::is_empty(root/"state/incoming"));
    assert(read_file(root/("state/pieces/"+f13.content+".json"))==f13.doc); // kept for the next time
    // An installed package goes out as <ID>.pkg and is handed to ShadowMount+ to install.
    fs::remove(root/"apps/PPSA00012");
    hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00012",&error));wait("receive","done");
    assert(read_file(root/"state/packages/PPSA00012.pkg")==package);
    { std::lock_guard<std::mutex> lock(install_mu); assert(installed_packages.size()==1&&installed_packages[0]==(root/"state/packages/PPSA00012.pkg").string()); }
    // Several consoles serve the same title: chunks come from every one, one that fails mid-way is dropped
    // and its chunks go to the others, one that never answers is skipped.
    fs::remove(root/"lib/PPSA00013.exfat"); { std::lock_guard<std::mutex> lock(hosts_mu); chunk_hosts.clear(); }
    hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00013",&error,"Image Game",0,{"127.0.0.2","127.0.0.3","10.9.9.9"}));
    got=wait("receive","done"); assert(read_file(root/"lib/PPSA00013.exfat")==image&&fs::is_empty(root/"state/incoming"));
    { uint64_t sum=0; std::map<std::string,std::string> states;
      for(const auto &src:got.Get("sources").items()) { sum+=src.GetInt("bytes"); if(src.GetString("host")=="127.0.0.3") assert(src.GetInt("bytes")==0); states[src.GetString("host")]=src.GetString("state"); }
      assert(states.size()==4&&states["127.0.0.1"]=="active"&&states["127.0.0.2"]=="active"&&states["10.9.9.9"]=="failed");
      if(states["127.0.0.3"]=="different"||sum!=image.size()) { std::cerr<<got.Get("sources").str()<<PeerStatus()<<"\n"; assert(false); } }
    { std::lock_guard<std::mutex> lock(hosts_mu); assert(!chunk_hosts.empty());
      for(const auto &h:chunk_hosts) assert(h=="127.0.0.1"||h=="127.0.0.2"); }
    // The library now holds PPSA00013, so this console no longer offers to download it.
    hide_games=1; assert(!PeerDownload("127.0.0.1",7173,"PPSA00013",&error)&&error.find("already has")!=std::string::npos);
    assert(!PeerBusy());

    // A PS5 package (FIH) is checked against its own header and container: the catalog pins those and
    // their block digests (SHA3-256, stored byte-reversed) vouch for every 64 KiB of the image. Nothing is
    // published for it, and nobody reads the whole file to propose it.
    {
        const uint64_t blocks=80, container=0x10000+blocks*0x10000;
        std::string ps5(container+4096,'\0');
        for(uint64_t i=0x10000;i<container;i++) ps5[i]=static_cast<char>((i*131+i/65536)%253);
        auto le64=[&](size_t at,uint64_t v){ for(int b=0;b<8;b++) ps5[at+b]=static_cast<char>(v>>(8*b)); };
        auto be32=[&](size_t at,uint32_t v){ for(int b=0;b<4;b++) ps5[at+b]=static_cast<char>(v>>(8*(3-b))); };
        ps5.replace(0,4,"\x7F""FIH"); ps5[6]=3; le64(0x10,0x10000); le64(0x18,blocks*0x10000); le64(0x58,container);
        ps5.replace(container,4,"\x7F""CNT"); const std::string cid="UP9000-PPSA00019_00-PEERSHAREPS5PKG0"; ps5.replace(container+0x40,cid.size(),cid);
        be32(container+0x10,1); be32(container+0x18,0x100); be32(container+0x100,0x40A); be32(container+0x110,0x200); be32(container+0x114,blocks*32);
        for(uint64_t k=0;k<blocks;k++) {
            unsigned char d[32]; Sha3_256(ps5.data()+0x10000+k*0x10000,0x10000,d);
            for(int b=0;b<32;b++) ps5[container+0x200+k*32+b]=static_cast<char>(d[31-b]);
        }
        write_file(root/"shelf/ps5.pkg",ps5);
        const auto saved=games_json; games_json="{\"games\":["+Game("PPSA00019","PS5 Package",root/"shelf/ps5.pkg","pkg")+"]}";
        const auto f=Fingerprinted("PPSA00019"); assert(f.scheme=="ps5pkg"&&f.size==ps5.size());
        { std::string c,sc,doc; assert(PeerFingerprintPath((root/"shelf/ps5.pkg").string(),"PPSA00019",&c,&sc,&doc,&error)&&c==f.content&&sc=="ps5pkg"&&doc.empty()); }
        Publish(ApproveFound(f.content,f.scheme,"",f.size,"PPSA00019","","PS5 Package"));
        // One changed image byte: the header and container still match, that block does not.
        auto bad=ps5; bad[0x10000+70*0x10000+77]^=1; write_file(root/"shelf/ps5.pkg",bad);
        hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00019",&error)); failed=wait("receive","failed");
        assert(failed.GetString("error").find("does not match the catalog")!=std::string::npos&&!fs::exists(root/"state/packages/PPSA00019.pkg"));
        assert(fs::exists(root/("state/verify/"+f.content+".cnt"))); // the good container is kept
        // A changed container is refused before any of the image is fetched.
        fs::remove_all(root/"state/verify"); bad=ps5; bad[container+0x300]^=1; write_file(root/"shelf/ps5.pkg",bad);
        hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00019",&error)); failed=wait("receive","failed");
        assert(failed.GetString("error").find("Transfer refused")!=std::string::npos&&failed.GetString("error").find("match the catalog")!=std::string::npos);
        write_file(root/"shelf/ps5.pkg",ps5);
        hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00019",&error)); wait("receive","done");
        assert(read_file(root/"state/packages/PPSA00019.pkg")==ps5);
        games_json=saved; fs::remove(root/"shelf/ps5.pkg"); assert(!PeerBusy());
    }

    // Signed catalogs: only the title contents a trusted list approves are listed, served and accepted.
    const std::string seed_a(64,'a'), seed_b(64,'b'), seed_c(64,'c');
    auto key_a=Sign(seed_a,1,root/"probe-a.json"), key_b=Sign(seed_b,1,root/"probe-b.json"), key_c=Sign(seed_c,1,root/"probe-c.json");
    SignedCatalogSetKeys({key_a,key_b}); assert(SignedCatalogEnabled()); // drops key D and its lists
    fs::remove(root/"lib/PPSA00013.exfat");
    auto titles_of=[](const std::string &body){ JsonValue j; assert(JsonValue::Parse(body,&j)); return j.Get("titles").items(); };
    assert(titles_of(PeerCatalog().body).empty());                       // nothing approved yet
    { auto all=titles_of(PeerCatalog("192.168.0.9").body); assert(all.size()==3&&!all[0].GetBool("approved",true)); }
    assert(titles_of(PeerCatalog("8.8.8.8").body).empty());              // review mode is LAN only
    assert(PeerCatalogManifest("PPSA00013").status==404);
    hide_games=1; assert(JsonValue::Parse(PeerDiscover({"127.0.0.1"}),&found)&&found.Get("peers").items()[0].Get("titles").items().empty());
    // Bad signature, an untrusted key and junk are refused.
    Sign(seed_a,5,root/"a5.json",approve13("01.020.000","Approved Name"));
    auto a5=read_file(root/"a5.json"); auto tampered=a5; tampered.replace(tampered.find("Approved Name"),8,"Tampered");
    assert(!SignedCatalogAccept(tampered,&error)&&error.find("signature")!=std::string::npos);
    Sign(seed_c,9,root/"c9.json",approve13("1","X"));
    assert(!SignedCatalogAccept(read_file(root/"c9.json"),&error)&&error.find("does not trust")!=std::string::npos);
    assert(!SignedCatalogAccept("{}",&error)&&!SignedCatalogAccept("x",&error));
    // A list that approves other bytes under the same ID and size gets listed, but without the piece
    // list of those bytes the receiver refuses before writing anything.
    Sign(seed_b,3,root/"b3.json","--fake PPSA00013 "+std::to_string(f13.size));
    assert(SignedCatalogAccept(read_file(root/"b3.json"),&error));
    assert(titles_of(PeerCatalog().body).size()==1);
    hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00013",&error)); failed=wait("receive","failed");
    assert(failed.GetString("error").find("piece list")!=std::string::npos&&fs::is_empty(root/"state/incoming")&&!fs::exists(root/"lib/PPSA00013.exfat"));
    // The real approval: listed under the catalog's name and version, and downloads.
    assert(SignedCatalogAccept(a5,&error)); assert(SignedCatalogAccept(a5,&error)); // the same list again is fine
    Sign(seed_b,7,root/"b7.json"); assert(SignedCatalogAccept(read_file(root/"b7.json"),&error)); // B revokes its approval
    assert(SignedCatalogApprovals().size()==1);
    hide_games=1; assert(JsonValue::Parse(PeerDiscover({"127.0.0.1"}),&found));
    { auto t=found.Get("peers").items()[0].Get("titles").items(); assert(t.size()==1&&t[0].GetString("name")=="Approved Name"&&t[0].GetString("version")=="01.020.000"); }
    // Discovery also lists the whole catalog, served or not, for Explore.
    { auto c=found.Get("catalog").items(); assert(c.size()==1&&c[0].GetString("title")=="PPSA00013"&&c[0].GetString("name")=="Approved Name"&&c[0].GetString("version")=="01.020.000"&&c[0].Get("serving").IsBool()&&c[0].Get("installed").IsBool()&&!c[0].GetBool("installed")); }
    hide_games=1; assert(PeerDownload("127.0.0.1",7173,"PPSA00013",&error)); got=wait("receive","done");
    assert(read_file(root/"lib/PPSA00013.exfat")==image);
    // Anti-rollback: an older list from the same key is refused; a newer one replaces it and
    // can revoke. Lists survive a restart.
    Sign(seed_a,4,root/"a4.json",approve13("01.020.000","Old"));
    assert(!SignedCatalogAccept(read_file(root/"a4.json"),&error)&&error.find("older")!=std::string::npos);
    assert(!SignedCatalogAccept(read_file(root/"b3.json"),&error));
    PeerInit((root/"state").string(),(root/"lib").string(),(root/"apps").string());
    assert(SignedCatalogSeqs().size()==2&&SignedCatalogSeqs()[key_a]==5&&SignedCatalogSeqs()[key_b]==7);
    // The lists come from the repository: discovery fetches <url>signed/<key>.json for every trusted key
    // and keeps only newer, correctly signed ones; a forged file there changes nothing.
    github.clear(); SignedCatalogReset(); assert(SignedCatalogApprovals().empty());
    github["signed/"+key_a+".json"]=a5; github["signed/"+key_b+".json"]=tampered;
    hide_games=1; assert(JsonValue::Parse(PeerDiscover({"127.0.0.1"}),&found));
    assert(SignedCatalogSeqs()[key_a]==5&&!SignedCatalogSeqs().count(key_b)&&SignedCatalogApprovals().size()==1);
    { auto t=found.Get("peers").items()[0].Get("titles").items(); assert(t.size()==1); }
    github["signed/"+key_b+".json"]=read_file(root/"b7.json"); PeerSyncCatalog(); assert(SignedCatalogSeqs()[key_b]==7);
    PeerSetCatalogUrl(""); github.clear();
    Sign(seed_a,6,root/"a6.json"); assert(SignedCatalogAccept(read_file(root/"a6.json"),&error)&&SignedCatalogApprovals().empty());
    assert(titles_of(PeerCatalog().body).empty());
    SignedCatalogSetKeys({});
    std::cout<<"Native transfer: title folders/packages/images, catalog-gated sharing, proofs, pause/restart/resume, piece lists, PS5 package digests, corruption, space, codes, traversal, symlinks, no-overwrite, catalog, discovery, downloads, multi-source downloads and signed catalogs passed\n";
}
