// C++20, peer_transfer.cpp — title sharing by title ID, checked chunk by chunk against the signed catalog,
// with disk resume.
#include "peer_transfer.hpp"
#include "content_scheme.hpp"
#include "digest.hpp"
#include "downloader_http.hpp"
#include "file_manager.hpp"
#include "json_value.hpp"
#include "json_writer.hpp"
#include "log.hpp"
#include "signed_catalog.hpp"
#include "title_id.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <thread>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <map>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <set>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstring>
#include <vector>

namespace prospero {
namespace {
constexpr size_t kChunk = 4 * 1024 * 1024, kMaxEntries = 20000, kManifestLimit = 8 * 1024 * 1024,
                 kParamLimit = 1024 * 1024, kCatalogLimit = 1024 * 1024, kPiecesLimit = 64 * 1024 * 1024;
constexpr uint64_t kMaxSize = 1ULL << 50;
constexpr int kPeerPort = 7173;
using Clock = std::chrono::steady_clock;
struct Fd {
    int value;
    explicit Fd(int v) : value(v) { if (v < 0) throw std::runtime_error("Could not open file or folder"); }
    ~Fd() { close(value); }
    Fd(const Fd &) = delete;
};
// title: the title ID this entry belongs to; empty for a plain folder that only holds titles.
struct Entry { std::string path, title; uint64_t size = 0; bool dir = false; int64_t mtime = 0; };
struct Share {
    std::string state="preparing", error, code, id, base, manifest, current, path;
    // Catalog shares may send the root under another name (an installed app.pkg goes out as <ID>.pkg).
    std::string root_name, alias;
    std::map<std::string,std::string> known; // absolute path -> title ID, as ShadowMount+ identified it
    std::vector<Entry> entries;
    uint64_t total=0, expected=0;
    int64_t mtime=0;
    std::vector<std::string> titles;
    size_t included=0, skipped=0;
    std::atomic<bool> stop{false};
    Clock::time_point expires=Clock::now()+std::chrono::hours(24);
};
struct Receive {
    std::string state="connecting", error, host, code, title, folder, destination, current;
    int port=kPeerPort;
    uint64_t total=0, done=0;
    // Bytes of the chunk now arriving, not yet in `done`: progress moves as they come, not 4 MiB at a time.
    std::atomic<uint64_t> inflight{0};
    size_t completed=0, count=0;
    std::atomic<bool> stop{false};
    bool running=true, cancel=false;
    std::string name;    // display name, for the download list
    std::string staging; // Prospero-<id> folder inside `folder` while files arrive
    // Other consoles serving the same title. Those whose file list (paths and sizes) matches the first
    // one's share the chunks; every chunk is checked, so one sending other bytes drops out.
    std::vector<std::string> extra_hosts;
    struct Source { std::string host; int port=kPeerPort; uint64_t bytes=0; std::string state="checking", error; };
    std::vector<Source> sources; // guarded by mu
};
// kind: "image", "folder" or "pkg". path is absolute; alias is the name it is sent and installed under.
struct CatalogItem { std::string id, name, path, alias, kind, version; bool dir=false; uint64_t size=0; int64_t mtime=0; };
struct KnownTitle { std::string id, name, path, type, version; };
std::mutex mu;
std::shared_ptr<Share> share;
std::shared_ptr<Receive> receive;
// Catalog downloads wait here while another runs; the payload works through them on its own, so
// they go on after the app that queued them closes. Saved to queue.json across payload restarts.
struct Queued { std::string host, title, name; int port=kPeerPort; uint64_t size=0; std::vector<std::string> extra; };
std::deque<Queued> queue;
struct Finished { std::string title, name, state, error, destination; };
std::deque<Finished> history; // newest first, at most 30
std::string queue_path;
// Consoles that fetched a chunk of each title in the last minute: the catalog's "peers" count.
std::map<std::string,std::map<std::string,Clock::time_point>> downloaders;
size_t PeersOf(const std::string &title) {
    auto it=downloaders.find(title); if(it==downloaders.end()) return 0;
    auto now=Clock::now(); std::erase_if(it->second,[&](const auto &p){return now-p.second>std::chrono::seconds(60);});
    return it->second.size();
}
bool interrupted=false; // the saved download was still running when this payload last stopped
std::map<std::string,std::shared_ptr<Share>> catalog;
std::string state_dir, state_path, library_dir, apps_dir;
std::string shadowmount_url="http://127.0.0.1:10101";
// Rendezvous for peers on other networks: they announce there, and discovery asks it. Empty: LAN only.
#ifdef PEER_TRACKER_URL
std::string tracker_url=PEER_TRACKER_URL;
#else
std::string tracker_url;
#endif
// The catalog folder of the repository: <url>signed/<public key>.json, one per trusted key, and
// <url>pieces/<content>.json, the piece digests of the titles that need them.
#ifdef PEER_CATALOG_URL
std::string catalog_url=PEER_CATALOG_URL;
#else
std::string catalog_url;
#endif
bool Hex(const std::string &s,size_t n) { return s.size()==n && s.find_first_not_of("0123456789abcdef")==std::string::npos; }
void Require(bool condition,const char *error) { if(!condition) throw std::runtime_error(error); }
std::string Lower(std::string s) { std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return c>='A'&&c<='Z'?c+32:c;}); return s; }
bool ExfatName(const std::string &name) { return name.size()>6 && Lower(name).ends_with(".exfat"); }
std::string Leaf(const std::string &path) { auto slash=path.rfind('/'); return slash==std::string::npos?path:path.substr(slash+1); }
bool Relative(const std::string &p) {
    if(p.empty() || p.size()>1024 || p.front()=='/' || p.back()=='/') return false;
    for(size_t i=0;i<p.size();) { size_t n=ValidUtf8Length(p,i); if(!n)return false; i+=n; }
    size_t start=0;
    while(start<p.size()) {
        size_t end=p.find('/',start); if(end==std::string::npos) end=p.size();
        auto part=p.substr(start,end-start);
        if(part.empty() || part=="." || part==".." || part.size()>240 || part.starts_with(".pmgr-")) return false;
        for(unsigned char c:part) if(c<32 || c==127 || c=='\\') return false;
        start=end+1;
    }
    return true;
}
std::string Normalize(std::string p) { while(p.size()>1 && p.back()=='/') p.pop_back(); return p; }
void LocalPath(const std::string &p) {
    Require(p.size()>1 && p[0]=='/' && Relative(p.substr(1)),"Invalid local path");
    bool allowed = p == "/data" || p.starts_with("/data/") || p == "/user" || p.starts_with("/user/") || p.starts_with("/mnt/usb") || p.starts_with("/mnt/ext");
#ifdef PEER_HOST_TEST
    allowed = allowed || p.starts_with("/private/tmp/") || p.starts_with("/tmp/");
#endif
    Require(allowed && !IsKernelUnsafePath(p),"Choose a data or USB folder");
}
// Walk every component with O_NOFOLLOW, including the selected root, instead of trusting realpath snapshots.
int AtError(int rc) { return rc<0?errno:rc; }
// This libc returns *at() error numbers as positive values, so each openat() result is checked against fstatat().
int OpenAtChecked(int dirfd,const std::string &name,int flags,mode_t mode=0) {
    int fd=openat(dirfd,name.c_str(),flags,mode);
    struct stat expected{},actual{};
    bool same=fd>=3&&AtError(fstatat(dirfd,name.c_str(),&expected,AT_SYMLINK_NOFOLLOW))==0&&fstat(fd,&actual)==0&&actual.st_dev==expected.st_dev&&actual.st_ino==expected.st_ino;
    if(!same) { if(fd>=0) close(fd); throw std::runtime_error("Unsafe or unavailable folder entry"); }
    return fd;
}
int OpenDir(const std::string &p) {
    LocalPath(p);
    int fd=open("/",O_RDONLY|O_DIRECTORY);
    Require(fd>=0,"Could not open filesystem root");
    size_t start=1;
    while(start<p.size()) {
        size_t end=p.find('/',start); if(end==std::string::npos) end=p.size();
        int next;
        try { next=OpenAtChecked(fd,p.substr(start,end-start),O_RDONLY|O_DIRECTORY|O_NOFOLLOW); }
        catch(...) { close(fd); throw std::runtime_error("Folder unavailable or symbolic link refused"); }
        close(fd); fd=next; start=end+1;
    }
    return fd;
}
void EnsureDirectory(int root,const std::string &path) {
    struct stat st{};
    int found=AtError(fstatat(root,path.c_str(),&st,AT_SYMLINK_NOFOLLOW));
    if(found==0) {
        if(!S_ISDIR(st.st_mode)) throw std::runtime_error("Destination path is not a folder");
        return;
    }
    if(found!=ENOENT) throw std::runtime_error("Could not inspect folder: errno "+std::to_string(found));
    int made=AtError(mkdirat(root,path.c_str(),0700));
    if(made!=0&&made!=EEXIST) throw std::runtime_error("Could not create folder: errno "+std::to_string(made));
}
int OpenParent(int root,const std::string &path,bool create,std::string *leaf) {
    Require(Relative(path),"Unsafe relative filename");
    int fd=dup(root); Require(fd>=0,"Could not open parent folder");
    size_t start=0;
    for(;;) {
        size_t end=path.find('/',start);
        if(end==std::string::npos) { *leaf=path.substr(start); return fd; }
        auto name=path.substr(start,end-start);
        int next;
        try {
            if(create) EnsureDirectory(root,path.substr(0,end));
            next=OpenAtChecked(fd,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
        } catch(...) { close(fd); throw; }
        close(fd); fd=next; start=end+1;
    }
}
std::vector<std::string> ListDir(int fd) {
    DIR *raw=fdopendir(dup(fd)); Require(raw,"Could not list folder");
    std::unique_ptr<DIR,int(*)(DIR*)> dir(raw,closedir);
    std::vector<std::string> names; errno=0;
    while(auto *item=readdir(raw)) { std::string n=item->d_name; if(n!="."&&n!="..") names.push_back(n); Require(names.size()<=kMaxEntries,"Too many entries"); errno=0; }
    Require(errno==0,"Directory read failed"); std::sort(names.begin(),names.end()); return names;
}
void WriteAll(int fd,const char *p,size_t n) {
    while(n) { ssize_t got=write(fd,p,n); if(got<0 && errno==EINTR) continue; Require(got>0,"Could not write destination (space or device error)"); p+=got; n-=got; }
}
std::string ReadSmall(int fd,size_t max) {
    std::string out; char buf[4096];
    for(;;) { ssize_t n=read(fd,buf,sizeof buf); if(n<0 && errno==EINTR) continue; Require(n>=0,"Could not read metadata"); if(!n) return out; Require(out.size()+n<=max,"Metadata too large"); out.append(buf,n); }
}
void WriteFileAtomic(const std::string &path,const std::string &body) {
    auto tmp=path+".tmp"; Fd fd(open(tmp.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600));
    WriteAll(fd.value,body.data(),body.size()); Require(fsync(fd.value)==0,"Could not save state");
    Require(rename(tmp.c_str(),path.c_str())==0,"Could not commit state");
}
std::string RandomCode() {
    unsigned char bytes[16]; Fd fd(open("/dev/urandom",O_RDONLY)); size_t at=0;
    while(at<sizeof bytes) { ssize_t n=read(fd.value,bytes+at,sizeof bytes-at); if(n<0 && errno==EINTR) continue; Require(n>0,"Random source unavailable"); at+=n; }
    std::string result; for(unsigned char b:bytes) { result+="0123456789abcdef"[b>>4]; result+="0123456789abcdef"[b&15]; } return result;
}
bool SameCode(const std::string &a,const std::string &b) { if(a.size()!=b.size()) return false; unsigned d=0; for(size_t i=0;i<a.size();i++) d|=a[i]^b[i]; return d==0; }
bool LanHost(const std::string &host) {
    unsigned a,b,c,d; char extra;
    if(sscanf(host.c_str(),"%u.%u.%u.%u%c",&a,&b,&c,&d,&extra)!=4 || a>255 || b>255 || c>255 || d>255) return false;
    if(host!=std::to_string(a)+"."+std::to_string(b)+"."+std::to_string(c)+"."+std::to_string(d)) return false;
    return a==10 || (a==172 && b>=16 && b<=31) || (a==192 && b==168)
#ifdef PEER_HOST_TEST
        || a==127
#endif
        ;
}
// A peer typed in by hand may also be on the internet (e.g. a test server), as long as it is a plain
// unicast IPv4 address. Automatic discovery stays on the local subnet.
bool PeerHost(const std::string &host) {
    if(LanHost(host)) return true;
    unsigned a,b,c,d; char extra;
    if(sscanf(host.c_str(),"%u.%u.%u.%u%c",&a,&b,&c,&d,&extra)!=4 || a>255 || b>255 || c>255 || d>255) return false;
    if(host!=std::to_string(a)+"."+std::to_string(b)+"."+std::to_string(c)+"."+std::to_string(d)) return false;
    return a!=0 && a!=127 && !(a==169&&b==254) && !(a==100&&b>=64&&b<=127) && a<224;
}
std::string LibraryDir() { std::lock_guard<std::mutex> lock(mu); return library_dir; }
// Whether the signed catalog lists a title under this ID (any version). Without a catalog key in
// the build there is no catalog, and nothing is shared.
bool Listed(const std::string &id) {
    auto approvals=SignedCatalogApprovals();
    return std::any_of(approvals.begin(),approvals.end(),[&](const Approval &a){return a.title==id;});
}
// The top-level entry of every title in a transfer.
std::vector<size_t> TitleRoots(const std::vector<Entry> &entries) {
    std::map<std::string,size_t> at; for(size_t i=0;i<entries.size();i++) at[entries[i].path]=i;
    std::vector<size_t> out;
    for(size_t i=0;i<entries.size();i++) {
        const auto &e=entries[i]; if(e.title.empty()) continue;
        auto slash=e.path.rfind('/');
        if(slash!=std::string::npos) { auto p=at.find(e.path.substr(0,slash)); if(p!=at.end()&&!entries[p->second].title.empty()) continue; }
        out.push_back(i);
    }
    return out;
}
// Entries of the title rooted at entries[root], with their paths relative to the root ("" for the root).
std::vector<std::pair<size_t,std::string>> UnderRoot(const std::vector<Entry> &entries,size_t root) {
    const auto &top=entries[root].path; std::vector<std::pair<size_t,std::string>> out;
    for(size_t i=0;i<entries.size();i++) {
        const auto &p=entries[i].path;
        if(p==top) out.emplace_back(i,"");
        else if(p.size()>top.size()+1&&p.starts_with(top)&&p[top.size()]=='/') out.emplace_back(i,p.substr(top.size()+1));
    }
    return out;
}
// The catalog entry a title of this size falls under.
const Approval *ApprovalFor(const std::vector<Approval> &approvals,const std::string &title,uint64_t size) {
    for(const auto &a:approvals) if(a.title==title&&a.size==size) return &a;
    return nullptr;
}
// Title of a folder that holds sce_sys/param.json (else sce_sys/param.sfo), read like ShadowMount+.
// nullopt when it holds neither: the folder is a plain folder, not a title.
std::optional<TitleInfo> FolderTitle(int dir) {
    struct stat st{};
    if(AtError(fstatat(dir,"sce_sys",&st,AT_SYMLINK_NOFOLLOW))!=0||!S_ISDIR(st.st_mode)) return std::nullopt;
    Fd sys(OpenAtChecked(dir,"sce_sys",O_RDONLY|O_DIRECTORY|O_NOFOLLOW));
    for(std::string name:{"param.json","param.sfo"}) {
        if(AtError(fstatat(sys.value,name.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=0) continue;
        if(!S_ISREG(st.st_mode)||st.st_size<=0||static_cast<uint64_t>(st.st_size)>kParamLimit) return TitleInfo{};
        Fd file(OpenAtChecked(sys.value,name,O_RDONLY|O_NOFOLLOW)); auto body=ReadSmall(file.value,kParamLimit);
        return name=="param.json"?TitleFromParamJson(body):TitleFromParamSfo(body);
    }
    return std::nullopt;
}
uint64_t DirBytes(int dir,unsigned depth) {
    Require(depth<64,"Folder nested too deep"); uint64_t total=0;
    for(const auto &n:ListDir(dir)) {
        struct stat st{}; if(AtError(fstatat(dir,n.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=0) continue;
        if(S_ISREG(st.st_mode)) total+=st.st_size;
        else if(S_ISDIR(st.st_mode)) { Fd child(OpenAtChecked(dir,n,O_RDONLY|O_DIRECTORY|O_NOFOLLOW)); total+=DirBytes(child.value,depth+1); }
    }
    return total;
}
// Every game ShadowMount+ recognizes, in any format it mounts or installs: images (.exfat, .ffpkg,
// .ffpfs, .ffpfsc), title folders and installed packages (/user/app/<ID>/app.pkg). Empty when it is
// not running.
std::vector<KnownTitle> ShadowMountTitles() {
    std::vector<KnownTitle> out; std::string url; { std::lock_guard<std::mutex> lock(mu); url=shadowmount_url; }
    if(url.empty()) return out;
    DlResponse response;
    if(!DlRequest("POST",url+"/api/v1/games",{},"{}","application/json",&response)||response.status!=200) return out;
    JsonValue json; if(!JsonValue::Parse(response.body,&json)||!json.Get("games").IsArray()) return out;
    for(const auto &g:json.Get("games").items()) {
        KnownTitle t{g.GetString("title_id"),g.GetString("title_name"),Normalize(g.GetString("path")),g.GetString("source_type"),g.GetString("version")};
        if(!ValidTitleId(t.id)||t.path.size()<2||t.path[0]!='/'||!g.GetBool("source_available")) continue;
        if(t.type!="image"&&t.type!="folder"&&t.type!="pkg") continue;
        out.push_back(t);
    }
    return out;
}
// Titles directly inside the library folder that this code can identify on its own: exFAT images,
// packages and title folders. Used when ShadowMount+ does not answer, and for anything it has not seen.
std::vector<CatalogItem> ScanLibrary() {
    std::vector<CatalogItem> out; auto lib=LibraryDir();
    int raw; try { raw=OpenDir(lib); } catch(...) { return out; }
    Fd root(raw); std::vector<std::string> names; try { names=ListDir(root.value); } catch(...) { return out; }
    for(const auto &name:names) {
        if(name.starts_with(".")) continue;
        try {
            struct stat st{}; if(AtError(fstatat(root.value,name.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=0) continue;
            CatalogItem item; item.path=lib+"/"+name; item.alias=name; item.mtime=st.st_mtime;
            if(S_ISREG(st.st_mode)&&(ExfatName(name)||PkgName(name))) {
                Fd fd(OpenAtChecked(root.value,name,O_RDONLY|O_NOFOLLOW)); auto t=ExfatName(name)?ExfatTitle(fd.value):PkgTitle(fd.value);
                item.id=t.id; item.name=t.name; item.version=t.version; item.size=st.st_size; item.kind=ExfatName(name)?"image":"pkg";
            } else if(S_ISDIR(st.st_mode)) {
                Fd fd(OpenAtChecked(root.value,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW)); auto t=FolderTitle(fd.value);
                if(!t) continue;
                item.id=t->id; item.name=t->name; item.version=t->version; item.dir=true; item.kind="folder"; item.size=DirBytes(fd.value,0);
            } else continue;
            if(ValidTitleId(item.id)) out.push_back(item);
        } catch(...) {}
    }
    return out;
}
// What this console can serve: ShadowMount+'s games first, then whatever else the library holds.
std::vector<CatalogItem> CatalogItems() {
    std::vector<CatalogItem> out; std::set<std::string> ids;
    for(const auto &t:ShadowMountTitles()) {
        if(ids.count(t.id)) continue;
        try {
            auto split=t.path.find_last_of('/'); Fd parent(OpenDir(split?t.path.substr(0,split):"/")); auto name=t.path.substr(split+1);
            struct stat st{}; if(AtError(fstatat(parent.value,name.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=0) continue;
            CatalogItem item; item.id=t.id; item.name=t.name; item.version=t.version; item.path=t.path; item.kind=t.type; item.mtime=st.st_mtime;
            if(t.type=="folder") {
                if(!S_ISDIR(st.st_mode)) continue;
                Fd fd(OpenAtChecked(parent.value,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW)); item.dir=true; item.size=DirBytes(fd.value,0); item.alias=name;
            } else {
                if(!S_ISREG(st.st_mode)) continue;
                item.size=st.st_size;
                // An installed package is app.pkg in every title's folder: send it under its title ID.
                item.alias=t.type=="pkg"?t.id+".pkg":name;
                if(t.type=="image"&&!GameImageName(name)) continue;
            }
            ids.insert(t.id); out.push_back(item);
        } catch(...) {}
    }
    for(auto &item:ScanLibrary()) if(ids.insert(item.id).second) out.push_back(item);
    return out;
}
std::map<std::string,std::string> KnownPaths() {
    std::map<std::string,std::string> known; for(const auto &t:ShadowMountTitles()) known.emplace(t.path,t.id); return known;
}
// Titles this console already has: known to ShadowMount+, in its library, or installed (one folder per ID in apps_dir).
std::set<std::string> InstalledTitles() {
    std::set<std::string> ids; for(const auto &item:CatalogItems()) ids.insert(item.id);
    std::string apps; { std::lock_guard<std::mutex> lock(mu); apps=apps_dir; }
    if(DIR *raw=opendir(apps.c_str())) {
        std::unique_ptr<DIR,int(*)(DIR*)> dir(raw,closedir);
        while(auto *item=readdir(raw)) if(ValidTitleId(item->d_name)) ids.insert(item->d_name);
    }
    return ids;
}
// relative: the path in the manifest; disk: the absolute path on this console (they differ only when the
// root is sent under an alias).
void Walk(const std::shared_ptr<Share> &s,int parent,const std::string &name,const std::string &relative,const std::string &disk,unsigned depth,const std::string &title) {
    Require(!s->stop,"Sharing stopped"); Require(depth<64 && s->entries.size()<kMaxEntries,"Selection has too many files or nested folders");
    Require(Relative(relative),"Unsupported filename in selection");
    struct stat st{}; Require(fstatat(parent,name.c_str(),&st,AT_SYMLINK_NOFOLLOW)==0,"Could not inspect selected file");
    Require(S_ISREG(st.st_mode)||S_ISDIR(st.st_mode),"Symbolic links and special files are not shared");
    Entry entry; entry.path=relative; entry.dir=S_ISDIR(st.st_mode); entry.size=entry.dir?0:st.st_size; entry.mtime=st.st_mtime; entry.title=title;
    Require(entry.size<=kMaxSize,"File too large");
    if(entry.dir) {
        Fd fd(OpenAtChecked(parent,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW));
        if(title.empty()) {
            auto known=s->known.find(disk); std::optional<std::string> id;
            if(known!=s->known.end()) id=known->second; else if(auto found=FolderTitle(fd.value)) id=found->id;
            if(id) {
                std::lock_guard<std::mutex> lock(mu);
                if(!Listed(*id)) { s->skipped++; return; }
                s->included++; s->titles.push_back(*id); entry.title=*id;
            }
        }
        size_t mark=s->entries.size(); s->entries.push_back(entry);
        auto names=ListDir(fd.value);
        for(auto &n:names) Walk(s,fd.value,n,relative+"/"+n,disk+"/"+n,depth+1,entry.title);
        // A plain folder left with no title is dropped; a title folder is always sent whole.
        if(entry.title.empty()&&s->entries.size()==mark+1) s->entries.pop_back();
    } else {
        Fd fd(OpenAtChecked(parent,name,O_RDONLY|O_NOFOLLOW)); struct stat before{}; Require(fstat(fd.value,&before)==0 && S_ISREG(before.st_mode),"Selected file changed");
        if(entry.title.empty()) {
            // Outside a title folder a file is a title only when ShadowMount+ knows it, or when it is an
            // exFAT image or a package whose header names one; any other loose file is skipped.
            auto known=s->known.find(disk); std::string id;
            if(known!=s->known.end()) id=known->second;
            else if(ExfatName(name)) id=ExfatTitle(fd.value).id;
            else if(PkgName(name)) id=PkgTitle(fd.value).id;
            std::lock_guard<std::mutex> lock(mu);
            if(id.empty()||!Listed(id)) { s->skipped++; return; }
            s->included++; s->titles.push_back(id); entry.title=id;
        }
        { std::lock_guard<std::mutex> lock(mu); s->current=relative; }
        entry.size=before.st_size; entry.mtime=before.st_mtime;
        Require(s->total<=kMaxSize-entry.size,"Selection too large"); s->total+=entry.size; s->entries.push_back(entry);
    }
}
std::string Manifest(const Share &s) {
    std::vector<std::string> items;
    for(const auto &e:s.entries) items.push_back(JsonWriter().Str("path",e.path).Bool("dir",e.dir).Int("size",e.size).Str("title",e.title).Done());
    auto body=JsonWriter().Int("protocol",2).Str("id",s.id).Int("chunk_size",kChunk).Int("total",s.total).Raw("entries",JsonWriter::Array(items)).Done();
    Require(body.size()<=kManifestLimit,"Selection manifest too large"); return body;
}
struct PrepareJob { std::shared_ptr<Share> share; std::string path, alias, title; };
void *PrepareShare(void *arg) {
    std::unique_ptr<PrepareJob> job(static_cast<PrepareJob *>(arg));
    auto s=job->share;
    InstallCrashStack();
    try {
        auto split=job->path.find_last_of('/'); s->base=split?job->path.substr(0,split):"/"; s->root_name=job->path.substr(split+1);
        s->alias=job->alias.empty()?s->root_name:job->alias;
        if(!job->title.empty()) { std::lock_guard<std::mutex> lock(mu); s->included=1; s->titles={job->title}; }
        Fd base(OpenDir(s->base)); Walk(s,base.value,s->root_name,s->alias,job->path,0,job->title);
        Require(s->included>0,"No title in the selection is in the catalog");
        auto manifest=Manifest(*s);
        std::lock_guard<std::mutex> lock(mu); s->manifest=std::move(manifest); s->state=s->stop?"stopped":"ready";
    } catch(const std::exception &e) { std::lock_guard<std::mutex> lock(mu); s->state=s->stop?"stopped":"failed"; s->error=s->stop?"":e.what(); }
    return nullptr;
}
void StartThread(void *(*fn)(void *),void *payload) {
    pthread_attr_t attr; pthread_attr_init(&attr); pthread_attr_setstacksize(&attr,1024*1024); pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED);
    pthread_t tid; int rc=pthread_create(&tid,&attr,fn,payload); pthread_attr_destroy(&attr); Require(rc==0,"Could not start transfer worker");
}
void StartPrepare(const std::shared_ptr<Share> &s,const std::string &path,const std::string &alias="",const std::string &title="") {
    auto *job=new PrepareJob{s,path,alias,title};
    try { StartThread(PrepareShare,job); } catch(...) { delete job; throw; }
}
PeerReply ServeChunk(const std::shared_ptr<Share> &s,size_t index,uint64_t offset) {
    try {
        Require(index<s->entries.size(),"Invalid file index");auto &e=s->entries[index];Require(!e.dir&&offset<e.size,"Invalid file offset");
        auto path=e.path; if(path==s->alias||path.starts_with(s->alias+"/")) path=s->root_name+path.substr(s->alias.size());
        Fd root(OpenDir(s->base));std::string leaf;Fd parent(OpenParent(root.value,path,false,&leaf));Fd fd(OpenAtChecked(parent.value,leaf,O_RDONLY|O_NOFOLLOW));
        struct stat st{};Require(fstat(fd.value,&st)==0&&S_ISREG(st.st_mode)&&static_cast<uint64_t>(st.st_size)==e.size&&st.st_mtime==e.mtime,"Source changed; create a new share");
        std::string data(std::min<uint64_t>(kChunk,e.size-offset),'\0');size_t got=0;
        while(got<data.size()) { Require(!s->stop,"Sharing stopped");ssize_t n=pread(fd.value,data.data()+got,data.size()-got,offset+got);if(n<0&&errno==EINTR)continue;Require(n>0,"Source read failed");got+=n; }
        return {200,std::move(data),true};
    } catch(const std::exception &e) { return {409,e.what()}; }
}
std::string HostsJson(const std::vector<std::string> &hosts) {
    std::vector<std::string> quoted; for(const auto &h:hosts) quoted.push_back(JsonWriter::Quote(h)); return JsonWriter::Array(quoted);
}
std::vector<std::string> HostsFrom(const JsonValue &list,const std::string &primary) {
    std::vector<std::string> out;
    for(const auto &h:list.items()) if(h.IsString()&&PeerHost(h.str())&&h.str()!=primary&&std::find(out.begin(),out.end(),h.str())==out.end()&&out.size()<7) out.push_back(h.str());
    return out;
}
std::string ReceiveDescriptor(const Receive &r) {
    return JsonWriter().Str("host",r.host).Int("port",r.port).Str("code",r.code).Str("title",r.title).Str("folder",r.folder).Str("state",r.state).Str("destination",r.destination).Str("name",r.name).Str("staging",r.staging).Raw("hosts",HostsJson(r.extra_hosts)).Done();
}
void SaveReceive(const Receive &r) { WriteFileAtomic(state_path,ReceiveDescriptor(r)); }
std::string ManifestUrl(const Receive &r) { return r.title.empty()?"/api/peer/manifest?code="+r.code:"/api/peer/catalog/manifest?title="+r.title; }
std::string ChunkUrl(const Receive &r,size_t index,uint64_t offset) {
    return (r.title.empty()?"/api/peer/chunk?code="+r.code:"/api/peer/catalog/chunk?title="+r.title)+"&index="+std::to_string(index)+"&offset="+std::to_string(offset);
}
// A 202 for the manifest means the sender is still listing the title's files: wait for it.
// Chunk bytes are counted in r->inflight as they arrive; on success the caller moves them into `done`
// (under mu, with the matching subtraction), on failure they are taken back here.
std::string FetchFrom(const std::shared_ptr<Receive> &r,const std::string &host,int port,const std::string &path,size_t limit,bool manifest=false,int attempts=3) {
    for(int attempt=0;;) {
        Require(!r->stop,"Paused"); std::string body; DlResponse response;
        bool ok=DlStream("http://"+host+":"+std::to_string(port)+path,{},[&](const unsigned char *p,size_t n){
            if(n>limit || body.size()>limit-n) return false; body.append(reinterpret_cast<const char *>(p),n);
            if(!manifest) r->inflight+=n; return true;
        },[r]{return r->stop.load();},&response,false);
        if(ok && response.status==200) return body;
        if(!manifest) r->inflight-=body.size();
        Require(!r->stop,"Paused");
        if(manifest && ok && response.status==202) {
            { std::lock_guard<std::mutex> lock(mu); r->state="waiting"; }
            for(int i=0;i<10&&!r->stop;i++) usleep(100000);
            continue;
        }
        if(response.status==401||response.status==403||response.status==404||response.status==409) throw std::runtime_error("Share expired, code rejected, or source changed; check the sender");
        if(++attempt>=attempts) throw std::runtime_error("Connection failed; resume to retry");
        for(int i=0;i<10&&!r->stop;i++) usleep(100000);
    }
}
std::string Fetch(const std::shared_ptr<Receive> &r,const std::string &path,size_t limit,bool manifest=false) {
    return FetchFrom(r,r->host,r->port,path,limit,manifest);
}
// What two consoles must agree on to share chunks: every path and size (the bytes are checked chunk by
// chunk). Also names the staging folder, so a download resumes whichever console it continues from.
std::string ContentKey(const std::vector<Entry> &entries) {
    Sha256 hash;
    for(const auto &e:entries) { auto line=e.path+'\0'+std::to_string(e.size)+'\0'+(e.dir?"d":"f")+'\n'; hash.Add(line.data(),line.size()); }
    return hash.FinishHex().substr(0,32);
}
std::vector<Entry> ParseManifest(const std::string &body,std::string *id,uint64_t *total) {
    JsonValue json; Require(JsonValue::Parse(body,&json)&&json.GetInt("protocol")==2&&json.GetInt("chunk_size")==kChunk,"Unsupported transfer protocol");
    *id=json.GetString("id"); Require(Hex(*id,32),"Invalid share identity");
    const auto &list=json.Get("entries"); Require(list.IsArray()&&!list.items().empty()&&list.items().size()<=kMaxEntries,"Invalid file list");
    std::vector<Entry> entries; std::set<std::string> paths, files; *total=0;
    for(const auto &item:list.items()) {
        Entry e; e.path=item.GetString("path"); e.dir=item.GetBool("dir"); e.title=item.GetString("title"); auto size=item.GetNumber("size",-1);
        Require(Relative(e.path)&&item.Get("dir").IsBool()&&size>=0&&size<=kMaxSize&&std::floor(size)==size,"Invalid file metadata");
        auto folded=Lower(e.path);
        Require(paths.insert(folded).second,"Duplicate or case-colliding paths");
        e.size=static_cast<uint64_t>(size); Require(!e.dir||e.size==0,"Invalid folder size");
        if(!e.dir) files.insert(folded);
        Require(*total<=kMaxSize-e.size,"Transfer too large"); *total+=e.size; entries.push_back(e);
    }
    for(const auto &path:paths) for(size_t slash=path.find('/');slash!=std::string::npos;slash=path.find('/',slash+1)) Require(!files.count(path.substr(0,slash)),"File overlaps a directory");
    Require(json.GetInt("total",-1)==static_cast<long long>(*total),"Manifest total mismatch"); return entries;
}
// How a file proves the title it is sent as: an exFAT image or a package by its own contents, a title
// folder by its param file. UFS and PFS images (.ffpkg, .ffpfs, .ffpfsc) cannot be read without
// mounting: ShadowMount+ reads their ID when it mounts them.
enum Proof { kNoProof=0, kExfat, kPkg, kParamJson, kParamSfo };
// Every file belongs to a title; a title starts at a game image, a package or at a folder carrying
// sce_sys/param.json (else param.sfo), and everything inside it carries the same ID.
std::vector<Proof> CheckTitles(const std::vector<Entry> &entries) {
    std::map<std::string,size_t> at; for(size_t i=0;i<entries.size();i++) at[entries[i].path]=i;
    std::vector<Proof> proof(entries.size(),kNoProof); size_t titles=0;
    for(size_t i=0;i<entries.size();i++) {
        const auto &e=entries[i]; std::string parent_title;
        auto slash=e.path.rfind('/');
        if(slash!=std::string::npos) { auto p=at.find(e.path.substr(0,slash)); if(p!=at.end()) parent_title=entries[p->second].title; }
        if(!parent_title.empty()) { Require(e.title==parent_title,"Manifest mixes titles inside one title"); continue; }
        if(e.title.empty()) { Require(e.dir,"Manifest has a file that belongs to no title"); continue; }
        Require(ValidTitleId(e.title),"Invalid title ID in manifest"); titles++;
        if(!e.dir) {
            auto leaf=Leaf(e.path); Require(GameImageName(leaf)||PkgName(leaf),"A title file must be a game image or a package");
            proof[i]=ExfatName(leaf)?kExfat:PkgName(leaf)?kPkg:kNoProof; continue;
        }
        Proof kind=kParamJson; auto param=at.find(e.path+"/sce_sys/param.json");
        if(param==at.end()) { kind=kParamSfo; param=at.find(e.path+"/sce_sys/param.sfo"); }
        Require(param!=at.end()&&!entries[param->second].dir,"Title folder has no sce_sys/param.json or param.sfo");
        proof[param->second]=kind;
    }
    Require(titles>0,"Manifest holds no title");
    return proof;
}
// The received bytes must carry the ID the manifest claims, as ShadowMount+ will read it.
void ProveTitle(int fd,Proof proof,const Entry &e) {
    if(proof==kNoProof) return;
    std::string id;
    if(proof==kExfat) id=ExfatTitle(fd).id;
    else if(proof==kPkg) id=PkgTitle(fd).id;
    else { Require(lseek(fd,0,SEEK_SET)>=0,"Could not reread title file"); auto body=ReadSmall(fd,kParamLimit); id=(proof==kParamJson?TitleFromParamJson(body):TitleFromParamSfo(body)).id; }
    if(id!=e.title) throw std::runtime_error(e.path+" does not identify as "+e.title+"; not saved");
}
std::vector<std::string> TopLevel(const std::vector<Entry> &entries) {
    std::vector<std::string> out; for(const auto &e:entries) if(e.path.find('/')==std::string::npos) out.push_back(e.path); return out;
}
// Where a downloaded title goes: packages wait in state_dir/packages for ShadowMount+ to install them;
// images and folders go to the library, which ShadowMount+ scans and mounts.
std::string InstallDir(const std::string &name) {
    std::lock_guard<std::mutex> lock(mu); return PkgName(name)?state_dir+"/packages":library_dir;
}
void InstallPackage(const std::string &path) {
    std::string url; { std::lock_guard<std::mutex> lock(mu); url=shadowmount_url; }
    Require(!url.empty(),"ShadowMount+ is not configured");
    DlResponse response;
    if(!DlRequest("POST",url+"/api/v1/packages/install",{},JsonWriter().Str("path",path).Done(),"application/json",&response))
        throw std::runtime_error("Saved "+path+", but ShadowMount+ did not answer: "+response.error);
    if(response.status!=200) {
        JsonValue j; JsonValue::Parse(response.body,&j);
        throw std::runtime_error("Saved "+path+", but ShadowMount+ refused to install it: "+j.GetString("error","HTTP "+std::to_string(response.status)));
    }
}
// ---- Verification. Nobody hashes a title before sending it: the receiver gets what the catalog pins
// for it (the piece digests from the repository, or a PS5 package's own header and container) and
// checks every chunk as it arrives.
struct Verifier {
    bool pkg=false;
    std::map<size_t,std::string> pieces;  // pieces scheme: entry index -> raw 32-byte piece digests
    Ps5PkgLayout layout;                  // ps5pkg: the single file's layout, header and container
    std::string header;
    uint64_t digests=0;
    std::shared_ptr<Fd> container;
};
struct Verification { std::vector<Verifier> titles; std::map<size_t,size_t> of; }; // entry index -> titles[]
std::string CatalogUrl() { std::lock_guard<std::mutex> lock(mu); return catalog_url; }
std::string StateDir() { std::lock_guard<std::mutex> lock(mu); return state_dir; }
bool ReadFull(int fd,void *p,size_t n,uint64_t at) {
    auto *b=static_cast<char *>(p); size_t got=0;
    while(got<n) { ssize_t k=pread(fd,b+got,n-got,at+got); if(k<0&&errno==EINTR) continue; if(k<=0) return false; got+=k; }
    return true;
}
std::string ReadFileIfAny(const std::string &path,size_t limit) {
    int raw=open(path.c_str(),O_RDONLY|O_NOFOLLOW); if(raw<0) return "";
    Fd fd(raw); try { return ReadSmall(fd.value,limit); } catch(...) { return ""; }
}
std::string StateSubdir(const std::string &name) {
    auto d=StateDir()+"/"+name;
    if(mkdir(d.c_str(),0700)!=0&&errno!=EEXIST) throw std::runtime_error("Could not create "+d);
    return d;
}
// A catalog entry's piece digests: from state_dir/pieces, else from the repository (then kept).
bool PiecesFor(const std::shared_ptr<Receive> &r,const Approval &a,PiecesDoc *doc,std::string *error) {
    auto cache=StateDir()+"/pieces/"+a.content+".json";
    auto body=ReadFileIfAny(cache,kPiecesLimit);
    if(!body.empty()&&ParsePiecesDoc(body,doc,error)&&PiecesContent(*doc)==a.content) return true;
    auto url=CatalogUrl(); if(url.empty()) { *error="This build has no catalog address"; return false; }
    body.clear(); DlResponse response;
    bool ok=DlStream(url+"pieces/"+a.content+".json",{},[&](const unsigned char *p,size_t n){
        if(body.size()+n>kPiecesLimit) return false; body.append(reinterpret_cast<const char *>(p),n); return true;
    },[r]{return r->stop.load();},&response,true);
    Require(!r->stop,"Paused");
    if(!ok||response.status!=200) { *error="Could not get the catalog's piece list"; return false; }
    if(!ParsePiecesDoc(body,doc,error)||PiecesContent(*doc)!=a.content) { *error="The catalog's piece list is damaged"; return false; }
    try { StateSubdir("pieces"); WriteFileAtomic(cache,body); } catch(...) {}
    return true;
}
// SHA-256 of the ps5pkg content: the scheme's head, the 64 KiB header and the container read from fd.
std::string PkgContentFrom(int fd,uint64_t at,uint64_t length,const std::string &header,std::string *head,const std::function<bool()> &stop,std::atomic<uint64_t> *progress=nullptr) {
    Sha256 h; auto prefix=Ps5PkgContentHead(); h.Add(prefix.data(),prefix.size()); h.Add(header.data(),header.size());
    std::string buf;
    for(uint64_t done=0;done<length;) {
        Require(!stop(),"Paused");
        buf.resize(std::min<uint64_t>(kChunk,length-done)); Require(ReadFull(fd,buf.data(),buf.size(),at+done),"Could not read the package's container");
        if(head&&head->size()<1024*1024) head->append(buf,0,std::min<size_t>(buf.size(),1024*1024-head->size()));
        h.Add(buf.data(),buf.size()); done+=buf.size(); if(progress) *progress+=buf.size();
    }
    return h.FinishHex();
}
bool UsePkg(Verifier *v,const Ps5PkgLayout &layout,const std::string &header,const std::string &head,uint64_t length,std::shared_ptr<Fd> fd) {
    uint64_t digests=0; if(!Ps5PkgDigests(head,length,layout.blocks,&digests)) return false;
    v->pkg=true; v->layout=layout; v->header=header; v->digests=digests; v->container=std::move(fd); return true;
}
// A PS5 package: its header and container (about 0.1% of the file) are fetched first and must hash to
// a catalog entry's content; they then vouch for every 64 KiB block of the image.
bool PkgVerifier(const std::shared_ptr<Receive> &r,size_t index,const Entry &e,const std::vector<Approval> &candidates,Verifier *v) {
    if(e.dir||!PkgName(Leaf(e.path))||e.size<=kPkgBlock) return false;
    auto first=FetchFrom(r,r->host,r->port,ChunkUrl(*r,index,0),kChunk,true);
    Require(first.size()==std::min<uint64_t>(kChunk,e.size),"Incomplete transfer chunk");
    auto header=first.substr(0,kPkgBlock); Ps5PkgLayout layout;
    if(!Ps5PkgParse(header,e.size,&layout)) return false;
    auto dir=StateSubdir("verify"); uint64_t length=e.size-layout.container; auto stop=[r]{return r->stop.load();};
    // A container kept from an earlier attempt is checked again and reused.
    for(const auto &a:candidates) {
        int raw=open((dir+"/"+a.content+".cnt").c_str(),O_RDONLY|O_NOFOLLOW); if(raw<0) continue;
        auto fd=std::make_shared<Fd>(raw); std::string head;
        if(PkgContentFrom(fd->value,0,length,header,&head,stop)==a.content&&UsePkg(v,layout,header,head,length,fd)) return true;
    }
    auto temp=dir+"/incoming-"+RandomCode()+".cnt"; std::string content;
    try {
        Fd out(open(temp.c_str(),O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,0600));
        for(uint64_t done=0;done<length;) {
            auto part=FetchFrom(r,r->host,r->port,ChunkUrl(*r,index,layout.container+done),kChunk,true);
            Require(!part.empty()&&part.size()<=length-done,"Incomplete transfer chunk");
            WriteAll(out.value,part.data(),part.size()); done+=part.size();
        }
        Require(fsync(out.value)==0,"Could not save the package's container");
        content=PkgContentFrom(out.value,0,length,header,nullptr,stop);
    } catch(...) { (void)unlink(temp.c_str()); throw; }
    for(const auto &a:candidates) {
        if(content!=a.content) continue;
        auto path=dir+"/"+a.content+".cnt";
        Require(rename(temp.c_str(),path.c_str())==0,"Could not keep the package's container");
        auto fd=std::make_shared<Fd>(open(path.c_str(),O_RDONLY|O_NOFOLLOW)); std::string head;
        PkgContentFrom(fd->value,0,std::min<uint64_t>(length,1024*1024),header,&head,stop);
        if(UsePkg(v,layout,header,head,length,fd)) return true;
        throw std::runtime_error("The package's container has no block digests");
    }
    (void)unlink(temp.c_str());
    throw std::runtime_error("Transfer refused: the files of "+e.title+" do not match the catalog");
}
// Finds the catalog entry of every title in the transfer and what checks its chunks. Throws before
// anything is written when a title is not in the catalog or its files differ from the entry.
Verification PrepareVerification(const std::shared_ptr<Receive> &r,const std::vector<Entry> &entries) {
    auto approvals=SignedCatalogApprovals(); Verification out;
    for(size_t root:TitleRoots(entries)) {
        const auto &top=entries[root]; auto under=UnderRoot(entries,root);
        uint64_t size=0; for(const auto &[i,rel]:under) size+=entries[i].size;
        std::vector<Approval> candidates; for(const auto &a:approvals) if(a.title==top.title&&a.size==size) candidates.push_back(a);
        if(candidates.empty()) throw std::runtime_error("Transfer refused: these files of "+top.title+" are not in the catalog");
        // A piece list first: only a PS5 package has none, and only then is its header fetched.
        std::string type=ContentType(Leaf(top.path),top.dir), error; bool matched=false;
        for(const auto &a:candidates) {
            PiecesDoc doc; if(!PiecesFor(r,a,&doc,&error)) continue;
            if(doc.type!=type||doc.files.size()!=under.size()) continue;
            std::map<std::string,const PieceFile *> by_path; for(const auto &f:doc.files) by_path[f.path]=&f;
            Verifier pv; bool same=true;
            for(const auto &[i,rel]:under) {
                auto it=by_path.find(rel);
                if(it==by_path.end()||it->second->dir!=entries[i].dir||it->second->size!=entries[i].size) { same=false; break; }
                if(!entries[i].dir) pv.pieces[i]=it->second->pieces;
            }
            if(!same) continue;
            for(const auto &[i,rel]:under) if(!entries[i].dir) out.of[i]=out.titles.size();
            out.titles.push_back(std::move(pv)); matched=true; break;
        }
        if(matched) continue;
        Verifier v;
        if(PkgVerifier(r,root,top,candidates,&v)) { out.of[root]=out.titles.size(); out.titles.push_back(std::move(v)); continue; }
        throw std::runtime_error(error.empty()?"Transfer refused: the files of "+top.title+" do not match the catalog":error+" for "+top.title+"; resume to retry");
    }
    return out;
}
// Whether a chunk of entries[index] at `offset` holds exactly the bytes the catalog pins.
bool CheckChunk(const Verification &v,size_t index,uint64_t offset,const std::string &data) {
    auto it=v.of.find(index); if(it==v.of.end()||data.empty()) return false;
    const auto &t=v.titles[it->second];
    if(!t.pkg) {
        const auto &p=t.pieces.at(index); uint64_t k=offset/kPieceSize;
        if(offset%kPieceSize||data.size()>kPieceSize||(k+1)*32>p.size()) return false;
        unsigned char d[32]; Sha256Of(data.data(),data.size(),d); return std::memcmp(d,p.data()+k*32,32)==0;
    }
    if(offset%kPkgBlock) return false;
    std::string want;
    for(uint64_t at=0;at<data.size();at+=kPkgBlock) {
        uint64_t pos=offset+at, n=std::min<uint64_t>(kPkgBlock,data.size()-at);
        if(pos<kPkgBlock) { if(n!=kPkgBlock||std::memcmp(data.data()+at,t.header.data(),n)!=0) return false; }
        else if(pos<t.layout.container) {
            unsigned char d[32], stored[32]; if(n!=kPkgBlock) return false;
            if(!ReadFull(t.container->value,stored,32,t.digests+32*((pos-kPkgBlock)/kPkgBlock))) return false;
            Sha3_256(data.data()+at,n,d);
            for(int b=0;b<32;b++) if(d[b]!=stored[31-b]) return false;
        } else {
            want.resize(n); if(!ReadFull(t.container->value,want.data(),n,pos-t.layout.container)) return false;
            if(std::memcmp(data.data()+at,want.data(),n)!=0) return false;
        }
    }
    return true;
}
bool VerifyFile(const std::shared_ptr<Receive> &r,int fd,const Verification &v,size_t index,uint64_t size) {
    std::string buf;
    for(uint64_t at=0;at<size;at+=kChunk) {
        Require(!r->stop,"Paused"); buf.resize(std::min<uint64_t>(kChunk,size-at));
        if(!ReadFull(fd,buf.data(),buf.size(),at)||!CheckChunk(v,index,at,buf)) return false;
    }
    return true;
}
// Which 4 MiB chunks of a partial file are written and verified: <part>.map, one byte per chunk ('v').
// Maps from builds that verified whole files at the end ('1') are not trusted: those chunks come again.
std::vector<char> LoadChunkMap(int root,const std::string &part,const Entry &e,uint64_t partial_size) {
    size_t chunks=e.size?static_cast<size_t>((e.size+kChunk-1)/kChunk):0; std::vector<char> map(chunks,0);
    struct stat st{};
    if(AtError(fstatat(root,(part+".map").c_str(),&st,AT_SYMLINK_NOFOLLOW))==0) {
        Fd fd(OpenAtChecked(root,part+".map",O_RDONLY|O_NOFOLLOW)); auto bytes=ReadSmall(fd.value,chunks+1);
        if(bytes.size()==chunks) { for(size_t k=0;k<chunks;k++) map[k]=bytes[k]=='v'; return map; }
    }
    (void)partial_size;
    return map;
}
uint64_t DoneBytes(const Entry &e,const std::vector<char> &map) {
    uint64_t done=0; for(size_t k=0;k<map.size();k++) if(map[k]) done+=std::min<uint64_t>(kChunk,e.size-k*kChunk); return done;
}
// Downloads the missing chunks of one file with a few connections per source, each chunk checked and
// written at its own offset. A source that fails or sends other bytes is dropped and its chunk goes
// back to the others.
void ReceiveChunks(const std::shared_ptr<Receive> &r,int root,const std::string &part,int fd,size_t index,const Entry &e,uint64_t partial_size,const Verification &v) {
    auto map=LoadChunkMap(root,part,e,partial_size);
    Fd mapfd(OpenAtChecked(root,part+".map",O_RDWR|O_CREAT|O_NOFOLLOW,0600));
    { std::string bytes(map.size(),'0'); for(size_t k=0;k<map.size();k++) if(map[k]) bytes[k]='v';
      Require(pwrite(mapfd.value,bytes.data(),bytes.size(),0)==static_cast<ssize_t>(bytes.size()),"Could not save chunk map"); }
    std::deque<size_t> todo; for(size_t k=0;k<map.size();k++) if(!map[k]) todo.push_back(k);
    { std::lock_guard<std::mutex> lock(mu); r->done+=DoneBytes(e,map); }
    if(todo.empty()) return;
    std::vector<size_t> usable;
    { std::lock_guard<std::mutex> lock(mu); for(size_t s=0;s<r->sources.size();s++) if(r->sources[s].state=="active") usable.push_back(s); }
    Require(!usable.empty(),"No console is offering this title right now; resume to retry");
    std::mutex qm; std::string fatal; size_t workers=std::min<size_t>(todo.size(),std::min<size_t>(8,usable.size()*3));
    auto pick=[&](size_t preferred)->long {
        std::lock_guard<std::mutex> lock(mu);
        if(r->sources[preferred].state=="active") return static_cast<long>(preferred);
        for(size_t s:usable) if(r->sources[s].state=="active") return static_cast<long>(s);
        return -1;
    };
    auto work=[&](size_t w) {
        size_t preferred=usable[w%usable.size()];
        for(;;) {
            size_t k;
            { std::lock_guard<std::mutex> lock(qm); if(todo.empty()||!fatal.empty()||r->stop) return; k=todo.front(); todo.pop_front(); }
            long s=pick(preferred);
            if(s<0) { std::lock_guard<std::mutex> lock(qm); todo.push_front(k); if(fatal.empty()) fatal="Every console offering this title failed; resume to retry"; return; }
            preferred=static_cast<size_t>(s);
            std::string host; int port; { std::lock_guard<std::mutex> lock(mu); host=r->sources[s].host; port=r->sources[s].port; }
            uint64_t offset=static_cast<uint64_t>(k)*kChunk, want=std::min<uint64_t>(kChunk,e.size-offset);
            try {
                auto chunk=FetchFrom(r,host,port,ChunkUrl(*r,index,offset),kChunk);
                if(chunk.size()!=want) { r->inflight-=chunk.size(); throw std::runtime_error("Incomplete transfer chunk"); }
                if(!CheckChunk(v,index,offset,chunk)) { r->inflight-=chunk.size(); throw std::runtime_error("Sent data that does not match the catalog"); }
                size_t put=0;
                while(put<chunk.size()) { ssize_t n=pwrite(fd,chunk.data()+put,chunk.size()-put,offset+put); if(n<0&&errno==EINTR) continue;
                    if(n<=0) { r->inflight-=chunk.size(); std::lock_guard<std::mutex> lock(qm); fatal="Could not write destination (space or device error)"; return; } put+=n; }
                char one='v'; if(pwrite(mapfd.value,&one,1,k)!=1) { r->inflight-=chunk.size(); std::lock_guard<std::mutex> lock(qm); fatal="Could not save chunk map"; return; }
                std::lock_guard<std::mutex> lock(mu); r->done+=chunk.size(); r->inflight-=chunk.size(); r->sources[s].bytes+=chunk.size();
            } catch(const std::exception &ex) {
                { std::lock_guard<std::mutex> lock(qm); todo.push_front(k); }
                if(r->stop) return;
                std::lock_guard<std::mutex> lock(mu);
                // The only source failing is the transfer failing; with others it drops out.
                size_t active=0; for(size_t u:usable) active+=r->sources[u].state=="active";
                if(active<=1) { std::lock_guard<std::mutex> q(qm); if(fatal.empty()) fatal=ex.what(); return; }
                r->sources[s].state="failed"; r->sources[s].error=ex.what();
            }
        }
    };
    std::vector<std::thread> threads; for(size_t w=0;w<workers;w++) threads.emplace_back(work,w);
    for(auto &t:threads) t.join();
    Require(!r->stop,"Paused");
    if(!fatal.empty()) throw std::runtime_error(fatal);
    Require(todo.empty(),"Transfer incomplete; resume to retry");
}
// Builds before the content key named staging folders after the sender's manifest. A partial download
// left under such a name, holding exactly these files, is renamed so it continues instead of restarting.
void AdoptStaging(int parent,const std::string &folder,const std::string &dirname,const std::string &key) {
    struct stat st{};
    if(AtError(fstatat(parent,dirname.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=ENOENT) return;
    std::vector<std::string> names;
    { DIR *d=opendir(folder.c_str()); if(!d) return;
      while(auto *e=readdir(d)) { std::string n=e->d_name; if(n.starts_with("Prospero-")&&n!=dirname&&n.find('/')==std::string::npos) names.push_back(n); }
      closedir(d); }
    for(const auto &n:names) {
        try {
            Fd dir(OpenAtChecked(parent,n,O_RDONLY|O_DIRECTORY|O_NOFOLLOW));
            Fd marker(OpenAtChecked(dir.value,".pmgr-manifest.json",O_RDONLY|O_NOFOLLOW));
            std::string id; uint64_t total=0;
            if(ContentKey(ParseManifest(ReadSmall(marker.value,kManifestLimit),&id,&total))!=key) continue;
            if(renameat(parent,n.c_str(),parent,dirname.c_str())==0) return;
        } catch(...) {}
    }
}
void ReceiveFiles(const std::shared_ptr<Receive> &r) {
    auto manifest=Fetch(r,ManifestUrl(*r),kManifestLimit,true);
    std::string id; uint64_t total; auto entries=ParseManifest(manifest,&id,&total);
    auto proof=CheckTitles(entries);
    if(!r->title.empty()) {
        for(const auto &e:entries) Require(e.title.empty()||e.title==r->title,"The sender offered a different title than the one requested");
        // Catalog downloads end up in the library; refuse before downloading rather than after.
        for(const auto &name:TopLevel(entries)) {
            auto dir=InstallDir(name); Fd target(OpenDir(dir)); struct stat st{};
            if(AtError(fstatat(target.value,name.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=ENOENT) throw std::runtime_error(dir+"/"+name+" already exists; not overwritten");
        }
    }
    // The catalog's piece lists, or a PS5 package's header and container: fetched and checked first.
    { std::lock_guard<std::mutex> lock(mu); r->state="verifying"; }
    auto verification=PrepareVerification(r,entries);
    auto key=ContentKey(entries);
    Fd parent(OpenDir(r->folder)); auto dirname="Prospero-"+key; { std::lock_guard<std::mutex> lock(mu); r->staging=dirname; }
    AdoptStaging(parent.value,r->folder,dirname,key);
    int made=AtError(mkdirat(parent.value,dirname.c_str(),0700));
    bool created=made==0;
    Require(created||made==EEXIST,"Could not create transfer folder");
    Fd root(OpenAtChecked(parent.value,dirname,O_RDONLY|O_DIRECTORY|O_NOFOLLOW));
    if(created) {
        Fd marker(OpenAtChecked(root.value,".pmgr-manifest.json",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600));
        WriteAll(marker.value,manifest.data(),manifest.size()); Require(fsync(marker.value)==0,"Could not save manifest");
    } else {
        Fd marker(OpenAtChecked(root.value,".pmgr-manifest.json",O_RDONLY|O_NOFOLLOW));
        std::string saved_id; uint64_t saved_total=0; std::vector<Entry> saved;
        try { saved=ParseManifest(ReadSmall(marker.value,kManifestLimit),&saved_id,&saved_total); } catch(...) {}
        Require(!saved.empty()&&ContentKey(saved)==key,"Destination belongs to another transfer; choose another folder");
    }
    // The first console is a source; every other one that offers exactly the same files joins it.
    { std::lock_guard<std::mutex> lock(mu); r->sources.clear(); Receive::Source first; first.host=r->host; first.port=r->port; first.state="active"; r->sources.push_back(first); }
    if(!r->title.empty())
        for(const auto &host:r->extra_hosts) {
            Receive::Source s; s.host=host; s.port=r->port;
            try {
                std::string other_id; uint64_t other_total=0;
                auto other=ParseManifest(FetchFrom(r,host,r->port,ManifestUrl(*r),kManifestLimit,true,1),&other_id,&other_total);
                if(ContentKey(other)==key) s.state="active"; else { s.state="different"; s.error="Offers different files for this title"; }
            } catch(const std::exception &e) { Require(!r->stop,"Paused"); s.state="failed"; s.error=e.what(); }
            std::lock_guard<std::mutex> lock(mu); r->sources.push_back(s);
        }
    { std::lock_guard<std::mutex> lock(mu); r->destination=r->folder+"/"+dirname; r->total=total; r->done=0;r->completed=0;r->count=entries.size();r->state="receiving"; }
    // Reserve space for all remaining bytes. Existing regular files/partials are checked again below.
    uint64_t needed=0;
    for(size_t i=0;i<entries.size();i++) {
        auto &e=entries[i]; if(e.dir) continue; uint64_t have=0;
        std::string part=".pmgr-part-"+std::to_string(i); struct stat st{};
        if(fstatat(root.value,part.c_str(),&st,AT_SYMLINK_NOFOLLOW)==0&&S_ISREG(st.st_mode)&&st.st_size>=0&&static_cast<uint64_t>(st.st_size)<=e.size) have=st.st_size;
        try { have=std::min<uint64_t>(have,DoneBytes(e,LoadChunkMap(root.value,part,e,static_cast<uint64_t>(have)))); } catch(...) {}
        try { std::string leaf; Fd p(OpenParent(root.value,e.path,false,&leaf));
            if(fstatat(p.value,leaf.c_str(),&st,AT_SYMLINK_NOFOLLOW)==0&&S_ISREG(st.st_mode)&&static_cast<uint64_t>(st.st_size)==e.size) have=e.size;
        } catch(...) {}
        needed+=e.size-have;
    }
    uint64_t available; std::string space_error;
    Require(CheckFreeSpaceAtDirectory(r->folder+"/"+dirname,needed,&available,&space_error),"Not enough free space for the transfer");
    // Files that prove a title come first, so a mislabeled title fails before the rest is downloaded.
    std::vector<size_t> order(entries.size()); for(size_t i=0;i<order.size();i++) order[i]=i;
    std::stable_partition(order.begin(),order.end(),[&](size_t i){return proof[i]!=kNoProof;});
    for(size_t i:order) {
        Require(!r->stop,"Paused"); const auto &e=entries[i]; std::string leaf;
        Fd p(OpenParent(root.value,e.path,true,&leaf));
        { std::lock_guard<std::mutex> lock(mu);r->current=e.path; }
        if(e.dir) {
            EnsureDirectory(root.value,e.path);
            Fd child(OpenAtChecked(p.value,leaf,O_RDONLY|O_DIRECTORY|O_NOFOLLOW));
        } else {
            struct stat existing{};
            int found=AtError(fstatat(root.value,e.path.c_str(),&existing,AT_SYMLINK_NOFOLLOW));
            if(found==0) {
                Require(S_ISREG(existing.st_mode)&&static_cast<uint64_t>(existing.st_size)==e.size,"Destination file exists and differs; it was not overwritten");
                Fd fd(OpenAtChecked(root.value,e.path,O_RDONLY|O_NOFOLLOW));
                Require(VerifyFile(r,fd.value,verification,i,e.size),"Destination file differs; it was not overwritten");
                ProveTitle(fd.value,proof[i],e);
                std::lock_guard<std::mutex> lock(mu);r->done+=e.size;r->completed++;continue;
            }
            if(found!=ENOENT) throw std::runtime_error("Could not inspect destination: errno "+std::to_string(found));
            auto part=".pmgr-part-"+std::to_string(i);
            Fd fd(OpenAtChecked(root.value,part,O_RDWR|O_CREAT|O_NOFOLLOW,0600)); struct stat st{};
            Require(fstat(fd.value,&st)==0&&S_ISREG(st.st_mode)&&st.st_nlink==1&&st.st_size>=0&&static_cast<uint64_t>(st.st_size)<=e.size,"Invalid partial file");
            ReceiveChunks(r,root.value,part,fd.value,i,e,static_cast<uint64_t>(st.st_size),verification);
            Require(fsync(fd.value)==0,"Could not flush destination file");
            Require(ftruncate(fd.value,e.size)==0,"Could not size destination file");
            try { ProveTitle(fd.value,proof[i],e); } catch(...) { (void)ftruncate(fd.value,0); (void)unlinkat(root.value,(part+".map").c_str(),0); throw; }
            Require(!r->stop,"Paused");
            int late=AtError(fstatat(root.value,e.path.c_str(),&existing,AT_SYMLINK_NOFOLLOW));
            if(late==0) throw std::runtime_error("Destination appeared during transfer; not overwritten");
            if(late!=ENOENT) throw std::runtime_error("Could not inspect destination: errno "+std::to_string(late));
            Require(AtError(renameat(root.value,part.c_str(),root.value,e.path.c_str()))==0,"Could not finalize verified file");
            (void)unlinkat(root.value,(part+".map").c_str(),0);
        }
        { std::lock_guard<std::mutex> lock(mu);r->completed++; }
    }
    if(r->title.empty()) return;
    // Every file is verified: move the title where ShadowMount+ installs it.
    { std::lock_guard<std::mutex> lock(mu);r->state="installing"; }
    auto names=TopLevel(entries); std::string placed;
    for(const auto &name:names) {
        auto dir=InstallDir(name); Fd target(OpenDir(dir)); struct stat st{};
        if(AtError(fstatat(target.value,name.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=ENOENT) throw std::runtime_error(dir+"/"+name+" already exists; not overwritten");
        Require(AtError(renameat(root.value,name.c_str(),target.value,name.c_str()))==0,"Could not move the title into place");
        placed=dir+"/"+name;
        { std::lock_guard<std::mutex> lock(mu); r->destination=placed; }
        if(PkgName(name)) InstallPackage(placed);
    }
    (void)unlinkat(root.value,".pmgr-manifest.json",0); (void)unlinkat(parent.value,dirname.c_str(),AT_REMOVEDIR);
}
void Remember(const std::string &title,const std::string &name,const std::string &state,const std::string &error,const std::string &destination) {
    history.push_front({title,name,state,error,destination}); while(history.size()>30) history.pop_back();
}
void SaveQueue() {
    if(queue_path.empty()) return;
    std::vector<std::string> items;
    for(const auto &q:queue) items.push_back(JsonWriter().Str("host",q.host).Int("port",q.port).Str("title",q.title).Str("name",q.name).Int("size",q.size).Raw("hosts",HostsJson(q.extra)).Done());
    try { WriteFileAtomic(queue_path,JsonWriter().Raw("queue",JsonWriter::Array(items)).Done()); } catch(...) {}
}
// Deletes a cancelled download's staging folder: only inside the transfer folder, never following links.
void RemoveTreeAt(int parent,const std::string &name,int depth) {
    Require(depth<64,"Folder too deep");
    struct stat st{}; if(AtError(fstatat(parent,name.c_str(),&st,AT_SYMLINK_NOFOLLOW))!=0) return;
    if(S_ISDIR(st.st_mode)) {
        Fd dir(OpenAtChecked(parent,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW));
        std::vector<std::string> names;
        { int copy=dup(dir.value); Require(copy>=0,"Could not read folder"); DIR *d=fdopendir(copy); if(!d){close(copy);throw std::runtime_error("Could not read folder");}
          while(auto *e=readdir(d)) { std::string n=e->d_name; if(n!="."&&n!="..") names.push_back(n); } closedir(d); }
        for(const auto &n:names) RemoveTreeAt(dir.value,n,depth+1);
        (void)unlinkat(parent,name.c_str(),AT_REMOVEDIR);
    } else (void)unlinkat(parent,name.c_str(),0);
}
void RemoveStaging(const std::string &folder,const std::string &dirname) {
    Require(dirname.starts_with("Prospero-")&&Relative(dirname)&&dirname.find('/')==std::string::npos,"Invalid staging folder");
    Fd parent(OpenDir(folder)); RemoveTreeAt(parent.value,dirname,0);
}
void AdvanceQueue();
void *RunReceive(void *arg) {
    std::unique_ptr<std::shared_ptr<Receive>> holder(static_cast<std::shared_ptr<Receive> *>(arg)); auto r=*holder;
    InstallCrashStack();
    try { ReceiveFiles(r); std::lock_guard<std::mutex> lock(mu); r->state=r->stop?"paused":"done"; r->running=false; }
    catch(const std::exception &e) { std::lock_guard<std::mutex> lock(mu);r->state=r->stop?"paused":"failed";r->error=r->stop?"":e.what();r->running=false; }
    if(r->cancel) { try { if(!r->staging.empty()) RemoveStaging(r->folder,r->staging); } catch(...) {} std::lock_guard<std::mutex> lock(mu); r->state="cancelled"; r->error=""; }
    try { std::lock_guard<std::mutex> lock(mu); SaveReceive(*r);
        if(!r->title.empty()&&r->state!="paused") Remember(r->title,r->name,r->state,r->error,r->destination); } catch(...) {}
    if(r->state!="paused") AdvanceQueue();
    return nullptr;
}
bool StartReceive(const std::shared_ptr<Receive> &r,std::string *error) {
    try {
        std::lock_guard<std::mutex> lock(mu);Require(!receive||!receive->running,"A transfer is already running");SaveReceive(*r);
        auto *payload=new std::shared_ptr<Receive>(r);try{StartThread(RunReceive,payload);}catch(...){delete payload;throw;}receive=r;return true;
    } catch(const std::exception &e) {*error=e.what();return false;}
}
std::shared_ptr<Share> Authorized(const std::string &code) {
    std::lock_guard<std::mutex> lock(mu);
    if(!share||share->stop||share->state!="ready"||Clock::now()>=share->expires||!SameCode(code,share->code)) return {};
    return share;
}
// format: the name people know the title's file by (exfat, ffpkg, ffpfs, ffpfsc, pkg); empty for a folder.
std::string TitleJson(const std::string &id,const std::string &name,uint64_t size,const std::string &kind,const std::string &format="",const std::string &version="") {
    return JsonWriter().Str("title",id).Str("name",name).Int("size",size).Str("kind",kind).Str("format",format).Str("version",version).Done();
}
// A version another console sent, kept only when it looks like one (digits and dots, e.g. 01.010.000).
std::string CleanVersion(const std::string &v) {
    if(v.empty()||v.size()>16) return "";
    for(char c:v) if(!((c>='0'&&c<='9')||c=='.')) return "";
    return v;
}
std::string FormatOf(const CatalogItem &item) {
    if(item.kind=="pkg") return "pkg";
    if(item.kind!="image") return "";
    auto name=Lower(item.alias.empty()?item.path:item.alias); auto dot=name.rfind('.');
    return dot==std::string::npos||name.find('/',dot)!=std::string::npos?"":name.substr(dot+1);
}
// A format another console sent, kept only when it is a short lowercase word.
std::string CleanFormat(const std::string &f) {
    if(f.empty()||f.size()>8) return "";
    for(char c:f) if(!((c>='a'&&c<='z')||(c>='0'&&c<='9'))) return "";
    return f;
}
// Hosts on this console's IPv4 subnet (at most the /24 around it) that accept a connection on the
// PeerShare port, probed with non-blocking connects in batches.
std::vector<std::string> SweepSubnet() {
    std::vector<std::string> found;
#ifndef PEER_HOST_TEST
    ifaddrs *list=nullptr; if(getifaddrs(&list)!=0) return found;
    uint32_t self=0, mask=0;
    for(ifaddrs *item=list;item;item=item->ifa_next) {
        if(!item->ifa_addr||item->ifa_addr->sa_family!=AF_INET||!item->ifa_netmask||std::string(item->ifa_name).starts_with("lo")) continue;
        self=ntohl(reinterpret_cast<sockaddr_in *>(item->ifa_addr)->sin_addr.s_addr);
        mask=ntohl(reinterpret_cast<sockaddr_in *>(item->ifa_netmask)->sin_addr.s_addr); break;
    }
    freeifaddrs(list);
    if(!self) return found;
    if(mask<0xFFFFFF00u) mask=0xFFFFFF00u;
    uint32_t net=self&mask, last=net|~mask;
    std::vector<uint32_t> hosts; for(uint32_t a=net+1;a<last;a++) if(a!=self) hosts.push_back(a);
    for(size_t start=0;start<hosts.size();start+=64) {
        std::vector<pollfd> fds; std::vector<uint32_t> addr;
        for(size_t i=start;i<std::min(hosts.size(),start+64);i++) {
            int fd=socket(AF_INET,SOCK_STREAM,0); if(fd<0) continue;
            fcntl(fd,F_SETFL,fcntl(fd,F_GETFL,0)|O_NONBLOCK);
            sockaddr_in sa{}; sa.sin_family=AF_INET; sa.sin_port=htons(kPeerPort); sa.sin_addr.s_addr=htonl(hosts[i]);
            int rc=connect(fd,reinterpret_cast<sockaddr *>(&sa),sizeof sa);
            if(rc!=0&&errno!=EINPROGRESS) { close(fd); continue; }
            fds.push_back({fd,POLLOUT,0}); addr.push_back(hosts[i]);
        }
        auto until=Clock::now()+std::chrono::milliseconds(700); std::vector<bool> done(fds.size(),false);
        while(Clock::now()<until) {
            std::vector<pollfd> waiting; std::vector<size_t> index;
            for(size_t i=0;i<fds.size();i++) if(!done[i]) { waiting.push_back(fds[i]); index.push_back(i); }
            if(waiting.empty()) break;
            int left=static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(until-Clock::now()).count());
            if(poll(waiting.data(),waiting.size(),std::max(left,1))<=0) break;
            for(size_t k=0;k<waiting.size();k++) if(waiting[k].revents) {
                size_t i=index[k]; done[i]=true; int err=0; socklen_t len=sizeof err;
                if(getsockopt(fds[i].fd,SOL_SOCKET,SO_ERROR,&err,&len)==0&&err==0) {
                    in_addr a{htonl(addr[i])}; char text[INET_ADDRSTRLEN]{}; if(inet_ntop(AF_INET,&a,text,sizeof text)) found.push_back(text);
                }
            }
        }
        for(auto &p:fds) close(p.fd);
    }
#endif
    return found;
}
bool GetCatalog(const std::string &host,std::string *body) {
    DlResponse response; body->clear();
    bool ok=DlStream("http://"+host+":"+std::to_string(kPeerPort)+"/api/peer/catalog",{},[&](const unsigned char *p,size_t n){
        if(body->size()+n>kCatalogLimit) return false; body->append(reinterpret_cast<const char *>(p),n); return true;
    },[]{return false;},&response,false);
    return ok&&response.status==200;
}
// Hosts a tracker lists as online, filtered like typed-in hosts: unicast IPv4 only, at most 16.
std::vector<std::string> TrackerPeers() {
    std::string url; { std::lock_guard<std::mutex> lock(mu); url=tracker_url; }
    std::vector<std::string> out; if(url.empty()) return out;
    std::string body; DlResponse response;
    bool ok=DlStream(url+"/api/tracker/peers",{},[&](const unsigned char *p,size_t n){
        if(body.size()+n>65536) return false; body.append(reinterpret_cast<const char *>(p),n); return true;
    },[]{return false;},&response,false);
    JsonValue json; if(!ok||response.status!=200||!JsonValue::Parse(body,&json)) return out;
    for(const auto &p:json.Get("peers").items()) { auto h=p.GetString("host"); if(PeerHost(h)&&out.size()<16) out.push_back(h); }
    return out;
}
// ---- Fingerprints, for proposing a title to the catalog (tools/catalog). A PS5 package reads only its
// header and container; anything else is read whole once, several pieces at a time.
struct FingerprintJob { std::string state="preparing", error, path, content, scheme; uint64_t size=0; int64_t mtime=0; std::atomic<uint64_t> hashed{0}, total{0}; };
std::map<std::string,std::shared_ptr<FingerprintJob>> fingerprints; // by title, guarded by mu
std::string Fingerprint(const std::string &path,const std::string &alias,const std::string &title,std::string *scheme,std::string *doc,
                        std::atomic<uint64_t> *hashed,std::atomic<uint64_t> *total,const std::function<bool()> &stop) {
    auto s=std::make_shared<Share>(); auto split=path.find_last_of('/');
    s->base=split?path.substr(0,split):"/"; s->root_name=path.substr(split+1); s->alias=alias.empty()?s->root_name:alias;
    { Fd base(OpenDir(s->base)); Walk(s,base.value,s->root_name,s->alias,path,0,title); }
    Require(!s->entries.empty(),"Nothing to fingerprint");
    const auto top=s->entries[0];
    if(!top.dir&&PkgName(top.path)&&top.size>kPkgBlock) {
        Fd fd(open(path.c_str(),O_RDONLY|O_NOFOLLOW)); std::string header(kPkgBlock,'\0'); Ps5PkgLayout layout;
        Require(ReadFull(fd.value,header.data(),header.size(),0),"Could not read the package");
        if(Ps5PkgParse(header,top.size,&layout)) {
            uint64_t length=top.size-layout.container; *total=length; std::string head; uint64_t digests=0;
            auto content=PkgContentFrom(fd.value,layout.container,length,header,&head,stop,hashed);
            Require(Ps5PkgDigests(head,length,layout.blocks,&digests),"The package's container has no block digests");
            *scheme="ps5pkg"; doc->clear(); return content;
        }
    }
    PiecesDoc d; d.type=ContentType(Leaf(top.path),top.dir);
    struct Task { size_t file; uint64_t piece; };
    std::vector<std::string> disk; std::vector<Task> tasks; uint64_t all=0;
    for(const auto &e:s->entries) {
        PieceFile f; f.path=e.path==s->alias?"":e.path.substr(s->alias.size()+1); f.dir=e.dir; f.size=e.size;
        f.pieces.assign(PieceCount(e.size)*32,'\0');
        if(!e.dir) for(uint64_t k=0;k<PieceCount(e.size);k++) tasks.push_back({d.files.size(),k});
        disk.push_back(f.path.empty()?path:path+"/"+f.path); all+=e.size; d.files.push_back(std::move(f));
    }
    *total=all;
    std::atomic<size_t> next{0}; std::mutex failure_mu; std::string failure;
    auto work=[&] {
        std::string buf;
        for(;;) {
            size_t t=next++; if(t>=tasks.size()||stop()) return;
            auto &f=d.files[tasks[t].file]; uint64_t at=tasks[t].piece*kPieceSize;
            int raw=open(disk[tasks[t].file].c_str(),O_RDONLY|O_NOFOLLOW);
            buf.resize(std::min<uint64_t>(kPieceSize,f.size-at));
            bool ok=raw>=0; if(ok) { Fd fd(raw); ok=ReadFull(fd.value,buf.data(),buf.size(),at); }
            if(!ok) { std::lock_guard<std::mutex> lock(failure_mu); if(failure.empty()) failure="Could not read "+disk[tasks[t].file]; next=tasks.size(); return; }
            unsigned char dg[32]; Sha256Of(buf.data(),buf.size(),dg); std::memcpy(&f.pieces[tasks[t].piece*32],dg,32);
            *hashed+=buf.size();
        }
    };
    size_t workers=std::min<size_t>(tasks.size(),6); std::vector<std::thread> threads;
    for(size_t w=0;w<workers;w++) threads.emplace_back(work);
    for(auto &t:threads) t.join();
    Require(!stop(),"Stopped"); if(!failure.empty()) throw std::runtime_error(failure);
    for(size_t i=0;i<d.files.size();i++) {
        struct stat st{}; if(d.files[i].dir) continue;
        Require(stat(disk[i].c_str(),&st)==0&&static_cast<uint64_t>(st.st_size)==d.files[i].size&&st.st_mtime==s->entries[i].mtime,"A file changed while it was read");
    }
    *scheme="pieces"; *doc=PiecesDocJson(d); return PiecesContent(d);
}
struct FingerprintArgs { std::shared_ptr<FingerprintJob> job; std::string path, alias, title; };
void *RunFingerprint(void *arg) {
    std::unique_ptr<FingerprintArgs> a(static_cast<FingerprintArgs *>(arg)); auto j=a->job;
    InstallCrashStack();
    try {
        std::string scheme, doc;
        auto content=Fingerprint(a->path,a->alias,a->title,&scheme,&doc,&j->hashed,&j->total,[]{return false;});
        if(scheme=="pieces") WriteFileAtomic(StateSubdir("pieces")+"/"+content+".json",doc);
        std::lock_guard<std::mutex> lock(mu); j->content=content; j->scheme=scheme; j->state="ready";
    } catch(const std::exception &e) { std::lock_guard<std::mutex> lock(mu); j->state="failed"; j->error=e.what(); }
    return nullptr;
}
// Fetches the list of each trusted key from the project repository and keeps it when newer than
// the one held (saved on disk, so the last good lists still apply offline).
void SyncCatalogs() {
    std::string url; { std::lock_guard<std::mutex> lock(mu); url=catalog_url; }
    if(url.empty()||!SignedCatalogEnabled()) return;
    for(const auto &key:SignedCatalogKeys()) {
        std::string body; DlResponse response;
        bool ok=DlStream(url+"signed/"+key+".json",{},[&](const unsigned char *p,size_t n){
            if(body.size()+n>kCatalogLimit*2) return false; body.append(reinterpret_cast<const char *>(p),n); return true;
        },[]{return false;},&response,true);
        std::string error; if(ok&&response.status==200) SignedCatalogAccept(body,&error);
    }
}
} // namespace
void PeerSetTrackerUrl(const std::string &url) { std::lock_guard<std::mutex> lock(mu); tracker_url=url; }
std::string PeerTrackerUrl() { std::lock_guard<std::mutex> lock(mu); return tracker_url; }

void PeerSetShadowMountUrl(const std::string &url) { std::lock_guard<std::mutex> lock(mu); shadowmount_url=url; }
void PeerInit(const std::string &dir,const std::string &library,const std::string &apps) {
#ifdef PEER_CATALOG_KEY
    SignedCatalogSetKeys(SignedCatalogParseKeys(PEER_CATALOG_KEY));
#endif
    SignedCatalogInit(dir+"/catalogs");
    std::lock_guard<std::mutex> lock(mu); state_dir=dir; state_path=dir+"/peer-receive.json";
    library_dir=Normalize(library); apps_dir=apps; catalog.clear(); fingerprints.clear();
    try { Fd fd(open(state_path.c_str(),O_RDONLY|O_NOFOLLOW)); JsonValue j;
        if(JsonValue::Parse(ReadSmall(fd.value,8192),&j)&&PeerHost(j.GetString("host"))&&(Hex(j.GetString("code"),32)||ValidTitleId(j.GetString("title")))) {
            auto r=std::make_shared<Receive>();r->host=j.GetString("host");r->port=j.GetInt("port");r->code=j.GetString("code");r->title=j.GetString("title");r->folder=j.GetString("folder");r->name=j.GetString("name").substr(0,255);r->extra_hosts=HostsFrom(j.Get("hosts"),r->host);
            if(auto st=j.GetString("staging");st.starts_with("Prospero-")&&st.find('/')==std::string::npos&&Relative(st)) r->staging=st;
            auto saved=j.GetString("state");
            interrupted=saved!="done"&&saved!="cancelled"&&saved!="failed"&&saved!="paused";
            if(r->port>0&&r->port<=65535) { LocalPath(r->folder);r->running=false;r->state=saved=="done"||saved=="cancelled"||saved=="failed"?saved:"paused";r->destination=j.GetString("destination");receive=r; }
        }
    } catch(...) {}
    if(!receive) interrupted=false;
    queue.clear(); history.clear(); queue_path=dir+"/queue.json";
    try { Fd fd(open(queue_path.c_str(),O_RDONLY|O_NOFOLLOW)); JsonValue j;
        if(JsonValue::Parse(ReadSmall(fd.value,65536),&j))
            for(const auto &q:j.Get("queue").items()) {
                Queued item{q.GetString("host"),q.GetString("title"),q.GetString("name").substr(0,255),static_cast<int>(q.GetInt("port",kPeerPort)),static_cast<uint64_t>(std::max<double>(0,q.GetNumber("size",0))),{}};
                item.extra=HostsFrom(q.Get("hosts"),item.host);
                if(PeerHost(item.host)&&ValidTitleId(item.title)&&item.port>0&&item.port<=65535&&queue.size()<64) queue.push_back(item);
            }
    } catch(...) {}
}
bool PeerBusy() {
    std::lock_guard<std::mutex> lock(mu);
    for(const auto &[id,s]:catalog) if(s->state=="preparing") return true;
    for(const auto &[id,f]:fingerprints) if(f->state=="preparing") return true;
    return (receive&&receive->running)||(share&&!share->stop&&(share->state=="preparing"||share->state=="ready")&&Clock::now()<share->expires);
}
std::string SourcesJson(const Receive &r) {
    std::vector<std::string> out;
    for(const auto &s:r.sources) out.push_back(JsonWriter().Str("host",s.host).Str("state",s.state).Str("error",s.error).Int("bytes",s.bytes).Done());
    return JsonWriter::Array(out);
}
std::string PeerStatus() {
    std::lock_guard<std::mutex> lock(mu); JsonWriter out;
    if(share) {
        auto state=Clock::now()>=share->expires?"expired":share->state;
        std::vector<std::string> titles; for(const auto &t:share->titles) titles.push_back(JsonWriter::Quote(t));
        out.Raw("share",JsonWriter().Str("state",state).Str("code",state=="ready"?share->code:"").Str("current",share->current).Str("error",share->error).Int("included",share->included).Int("skipped",share->skipped).Raw("titles",JsonWriter::Array(titles)).Done());
    } else out.Raw("share","null");
    if(receive) { auto &r=*receive;out.Raw("receive",JsonWriter().Str("state",r.state).Str("error",r.error).Str("current",r.current).Str("title",r.title).Str("name",r.name).Str("host",r.host).Str("folder",r.destination).Int("done",std::min(r.total,r.done+(r.running?r.inflight.load():0))).Int("total",r.total).Int("completed",r.completed).Int("count",r.count).Raw("sources",SourcesJson(r)).Done()); }
    else out.Raw("receive","null");
    std::vector<std::string> waiting, done;
    for(const auto &q:queue) waiting.push_back(JsonWriter().Str("title",q.title).Str("name",q.name).Str("host",q.host).Int("size",q.size).Done());
    for(const auto &h:history) done.push_back(JsonWriter().Str("title",h.title).Str("name",h.name).Str("state",h.state).Str("error",h.error).Str("folder",h.destination).Done());
    out.Raw("queue",JsonWriter::Array(waiting)).Raw("history",JsonWriter::Array(done));
    out.Raw("catalog",JsonWriter().Int("lists",SignedCatalogSeqs().size()).Int("titles",SignedCatalogApprovals().size()).Done());
    out.Str("build",__DATE__ " " __TIME__); return out.Done();
}
bool PeerShare(const std::string &path,std::string *error) {
    try {
        auto normalized=Normalize(path); LocalPath(normalized);
        auto s=std::make_shared<Share>();s->code=RandomCode();s->id=RandomCode();
        s->known=KnownPaths();
        std::lock_guard<std::mutex> lock(mu);Require(!share||share->state!="preparing","Wait for the current selection to finish");
        if(share) share->stop=true;
        StartPrepare(s,normalized); share=s; return true;
    } catch(const std::exception &e) { *error=e.what();return false; }
}
void PeerStopShare() { std::lock_guard<std::mutex> lock(mu);if(share){share->stop=true;if(share->state!="preparing")share->state="stopped";} }
PeerReply PeerManifest(const std::string &code) { auto s=Authorized(code);if(!s)return {403,"Share unavailable"};return {200,s->manifest}; }
PeerReply PeerChunk(const std::string &code,size_t index,uint64_t offset) { auto s=Authorized(code);if(!s)return {403,"Share unavailable"};return ServeChunk(s,index,offset); }
bool PeerReceive(const std::string &host,int port,const std::string &code,const std::string &folder,std::string *error) {
    try {
        Require(PeerHost(host)&&port>0&&port<=65535,"Enter an IPv4 address and valid port");Require(Hex(code,32),"Invalid pairing code");
        auto normalized=Normalize(folder);Fd dir(OpenDir(normalized));
        auto r=std::make_shared<Receive>();r->host=host;r->port=port;r->code=code;r->folder=normalized;
        return StartReceive(r,error);
    } catch(const std::exception &e) {*error=e.what();return false;}
}
namespace {
bool StartDownload(const Queued &q,std::string *error) {
    try {
        const auto &host=q.host; int port=q.port; const auto &title=q.title;
        Require(PeerHost(host)&&port>0&&port<=65535,"Enter an IPv4 address and valid port");Require(ValidTitleId(title),"Invalid title ID");
        Require(!InstalledTitles().count(title),"This console already has that title");
        std::string staging; { std::lock_guard<std::mutex> lock(mu); staging=state_dir+"/incoming"; }
        { Fd base(OpenDir(Normalize(staging.substr(0,staging.rfind('/'))))); EnsureDirectory(base.value,"incoming"); EnsureDirectory(base.value,"packages"); }
        Fd check(OpenDir(staging)); Fd lib(OpenDir(LibraryDir()));
        auto r=std::make_shared<Receive>();r->host=host;r->port=port;r->title=title;r->name=q.name;r->total=q.size;r->folder=staging;r->extra_hosts=q.extra;
        return StartReceive(r,error);
    } catch(const std::exception &e) {*error=e.what();return false;}
}
void AdvanceQueue() {
    for(;;) {
        Queued next;
        { std::lock_guard<std::mutex> lock(mu); if(queue.empty()||(receive&&(receive->running||receive->state=="paused"))) return; next=queue.front(); queue.pop_front(); SaveQueue(); }
        std::string error; if(StartDownload(next,&error)) return;
        std::lock_guard<std::mutex> lock(mu); Remember(next.title,next.name,"failed",error,"");
    }
}
}
bool PeerDownload(const std::string &host,int port,const std::string &title,std::string *error,const std::string &name,uint64_t size,const std::vector<std::string> &extra_hosts) {
    try {
        Require(PeerHost(host)&&port>0&&port<=65535,"Enter an IPv4 address and valid port");Require(ValidTitleId(title),"Invalid title ID");
        // StartDownload checks the library, now or when the queue reaches this title.
        Queued q{host,title,name.substr(0,255),port,size,{}};
        for(const auto &h:extra_hosts) if(PeerHost(h)&&h!=host&&std::find(q.extra.begin(),q.extra.end(),h)==q.extra.end()&&q.extra.size()<7) q.extra.push_back(h);
        { std::lock_guard<std::mutex> lock(mu);
            if(receive&&receive->title==title&&(receive->running||receive->state=="paused")) throw std::runtime_error("That title is already downloading");
            for(const auto &w:queue) if(w.title==title) throw std::runtime_error("That title is already in the queue");
            if(receive&&(receive->running||receive->state=="paused")) { Require(queue.size()<64,"The queue is full"); queue.push_back(q); SaveQueue(); return true; }
        }
        return StartDownload(q,error);
    } catch(const std::exception &e) {*error=e.what();return false;}
}
void PeerResumeInterrupted() {
    bool resume=false; { std::lock_guard<std::mutex> lock(mu); resume=interrupted&&receive&&!receive->running; interrupted=false; }
    std::string error;
    if(resume) { if(!PeerControl("resume",&error)) { std::lock_guard<std::mutex> lock(mu); if(receive){receive->state="failed";receive->error=error;} } return; }
    AdvanceQueue();
}
bool PeerQueueRemove(const std::string &title) {
    std::lock_guard<std::mutex> lock(mu); auto before=queue.size();
    std::erase_if(queue,[&](const Queued &q){return q.title==title;}); SaveQueue(); return queue.size()!=before;
}
void PeerClearHistory() { std::lock_guard<std::mutex> lock(mu); history.clear(); }
bool PeerControl(const std::string &action,std::string *error) {
    std::shared_ptr<Receive> next;
    { std::lock_guard<std::mutex> lock(mu);
        if(!receive){*error="No transfer to control";return false;}
        if(action=="pause"){if(receive->running)receive->stop=true;return true;}
        if(action=="cancel"){
            if(receive->running){receive->cancel=true;receive->stop=true;return true;}
            if(receive->state!="paused"){*error="Nothing to cancel";return false;}
            auto r=receive; r->cancel=true;
            try { if(!r->staging.empty()) RemoveStaging(r->folder,r->staging); } catch(...) {}
            r->state="cancelled"; r->error=""; try { SaveReceive(*r); } catch(...) {}
            if(!r->title.empty()) Remember(r->title,r->name,"cancelled","","");
            next=nullptr;
        }
        else {
        if(action!="resume"||receive->running||receive->state=="cancelled"){*error="Transfer must be paused before resuming";return false;}
        next=std::make_shared<Receive>();next->host=receive->host;next->port=receive->port;next->code=receive->code;next->title=receive->title;next->name=receive->name;next->folder=receive->folder;next->extra_hosts=receive->extra_hosts;
        }
    }
    if(!next) { AdvanceQueue(); return true; }
    return StartReceive(next,error);
}
PeerReply PeerCatalog(const std::string &reviewer) {
    try {
        auto approvals=SignedCatalogApprovals(); std::vector<std::string> items;
        bool review=!reviewer.empty()&&LanHost(reviewer);
        for(const auto &item:CatalogItems()) {
            bool approved=ApprovalFor(approvals,item.id,item.size);
            if(!approved&&!review) continue;
            size_t peers; { std::lock_guard<std::mutex> lock(mu); peers=PeersOf(item.id); }
            auto json=TitleJson(item.id,item.name,item.size,item.kind,FormatOf(item),CleanVersion(item.version));
            json.insert(json.size()-1,",\"peers\":"+std::to_string(peers)+(review?std::string(",\"approved\":")+(approved?"true":"false"):""));
            items.push_back(json);
        }
        return {200,JsonWriter().Int("protocol",1).Raw("titles",JsonWriter::Array(items)).Done()};
    } catch(const std::exception &e) { return {500,e.what()}; }
}
PeerReply PeerCatalogIcon(const std::string &title) {
    constexpr size_t kIconLimit=2u<<20;
    try {
        if(!ValidTitleId(title)) return {404,"Title not served"};
        for(const auto &item:CatalogItems()) {
            if(item.id!=title) continue;
            std::string png;
            auto read=[&](const std::string &path) {
                int raw=open(path.c_str(),O_RDONLY|O_NOFOLLOW); if(raw<0) return false; Fd fd(raw);
                struct stat st{}; if(fstat(fd.value,&st)!=0||!S_ISREG(st.st_mode)||st.st_size<=0||static_cast<uint64_t>(st.st_size)>kIconLimit) return false;
                png=ReadSmall(fd.value,kIconLimit); return !png.empty();
            };
            // ShadowMount+ registers what it mounts, so the system's own copy is there for most titles.
            bool found=read("/user/appmeta/"+title+"/icon0.png");
            if(!found&&item.kind=="folder") found=read(item.path+"/sce_sys/icon0.png");
            if(!found&&item.kind=="image"&&GameImageName(item.path)) {
                int raw=open(item.path.c_str(),O_RDONLY|O_NOFOLLOW);
                if(raw>=0) { Fd fd(raw); found=ReadExfatFile(fd.value,"sce_sys/icon0.png",kIconLimit,&png)&&!png.empty(); }
            }
            if(!found||png.size()<8||png.compare(0,8,"\x89PNG\r\n\x1a\n",8)!=0) return {404,"No icon"};
            return {200,std::move(png),true};
        }
        return {404,"Title not served"};
    } catch(const std::exception &e) { return {500,e.what()}; }
}
PeerReply PeerCatalogManifest(const std::string &title,const std::string &reviewer) {
    try {
        if(!ValidTitleId(title)) return {404,"Title not served"};
        std::optional<CatalogItem> item; for(auto &i:CatalogItems()) if(i.id==title) { item=i; break; }
        bool review=!reviewer.empty()&&LanHost(reviewer);
        if(!item||(!review&&!ApprovalFor(SignedCatalogApprovals(),title,item->size))) return {404,"Title not served"};
        std::lock_guard<std::mutex> lock(mu); auto &s=catalog[title];
        bool current=s&&s->path==item->path&&s->expected==item->size&&s->mtime==item->mtime&&s->state!="failed";
        if(current&&s->state=="ready") return {200,s->manifest};
        if(!current) {
            auto next=std::make_shared<Share>(); next->id=RandomCode(); next->path=item->path; next->expected=item->size; next->mtime=item->mtime;
            next->expires=Clock::time_point::max(); StartPrepare(next,item->path,item->alias,title); s=next;
        }
        return {202,JsonWriter().Str("state","preparing").Int("total",s->expected).Done()};
    } catch(const std::exception &e) { return {500,e.what()}; }
}
PeerReply PeerCatalogChunk(const std::string &title,size_t index,uint64_t offset,const std::string &client) {
    if(!client.empty()) { std::lock_guard<std::mutex> lock(mu); auto &seen=downloaders[title]; if(seen.size()<256||seen.count(client)) seen[client]=Clock::now(); }
    std::shared_ptr<Share> s;
    { std::lock_guard<std::mutex> lock(mu); auto it=catalog.find(title); if(it!=catalog.end()&&it->second->state=="ready") s=it->second; }
    if(!s) return {404,"Title not ready"};
    return ServeChunk(s,index,offset);
}
std::string PeerDiscover(const std::vector<std::string> &extra_hosts) {
    std::set<std::string> hosts; for(const auto &h:SweepSubnet()) hosts.insert(h);
    for(const auto &h:extra_hosts) if(PeerHost(h)) hosts.insert(h);
    for(const auto &h:TrackerPeers()) hosts.insert(h);
    std::set<std::string> installed=InstalledTitles();
    std::map<std::string,std::string> installed_version; std::map<std::string,CatalogItem> local;
    for(const auto &item:CatalogItems()) { installed_version.emplace(item.id,CleanVersion(item.version)); local.emplace(item.id,item); }
    // The signed catalog comes from the project repository only, checked against the built-in key.
    SyncCatalogs();
    std::vector<std::pair<std::string,JsonValue>> found;
    for(const auto &host:hosts) {
        std::string body; JsonValue json;
        if(!GetCatalog(host,&body)||!JsonValue::Parse(body,&json)||!json.Get("titles").IsArray()) continue;
        found.emplace_back(host,std::move(json));
    }
    auto approvals=SignedCatalogApprovals();
    std::vector<std::string> peers; size_t hidden_unlisted=0;
    for(const auto &[host,json]:found) {
        std::vector<std::string> titles;
        for(const auto &t:json.Get("titles").items()) {
            auto id=t.GetString("title"); auto size=t.GetNumber("size",0);
            if(!ValidTitleId(id)) continue;
            auto kind=t.GetString("kind"); if(kind!="image"&&kind!="folder"&&kind!="pkg") continue;
            auto bytes=size>0&&size<=kMaxSize?static_cast<uint64_t>(size):0;
            auto name=t.GetString("name").substr(0,255); auto version=CleanVersion(t.GetString("version"));
            // Only what the catalog lists, under the name and version the catalog gives it.
            auto *a=ApprovalFor(approvals,id,bytes); if(!a) { hidden_unlisted++; continue; }
            if(!a->name.empty()) name=a->name;
            version=CleanVersion(a->version);
            auto json=TitleJson(id,name,bytes,kind,CleanFormat(t.GetString("format")),version);
            auto peers=t.GetNumber("peers",0); json.insert(json.size()-1,",\"peers\":"+std::to_string(peers>0&&peers<1000?static_cast<int>(peers):0)
                +",\"installed\":"+(installed.count(id)?"true":"false")  // listed, but this console cannot download it again
                +",\"installed_version\":"+JsonWriter::Quote(installed.count(id)?installed_version[id]:""));
            titles.push_back(json);
        }
        peers.push_back(JsonWriter().Str("host",host).Int("port",kPeerPort).Raw("titles",JsonWriter::Array(titles)).Done());
    }
    // Every title the signed catalog lists, served right now or not, so Explore can show all of them.
    std::vector<std::string> listed; std::set<std::string> seen;
    for(const auto &a:approvals) {
        if(!ValidTitleId(a.title)||a.size==0||a.size>kMaxSize) continue;
        auto version=CleanVersion(a.version);
        if(!seen.insert(a.title+"|"+version+"|"+std::to_string(a.size)).second) continue;
        // serving: this console shares exactly this variant, so it is one of its seeds.
        auto mine=local.find(a.title); bool serving=mine!=local.end()&&mine->second.size==a.size;
        listed.push_back(JsonWriter().Str("title",a.title).Str("name",a.name.substr(0,255)).Int("size",a.size).Str("version",version)
            .Str("kind",serving?mine->second.kind:"").Str("format",serving?FormatOf(mine->second):"").Bool("serving",serving)
            .Bool("installed",installed.count(a.title)).Str("installed_version",installed.count(a.title)?installed_version[a.title]:"").Done());
    }
    return JsonWriter().Raw("peers",JsonWriter::Array(peers)).Raw("catalog",JsonWriter::Array(listed)).Int("scanned",hosts.size()).Int("hidden_unlisted",hidden_unlisted).Done();
}
PeerReply PeerCatalogFingerprint(const std::string &title,const std::string &client) {
    try {
        if(client.empty()||!LanHost(client)) return {403,"Fingerprints are for the local network"};
        if(!ValidTitleId(title)) return {404,"Title not served"};
        std::optional<CatalogItem> item; for(auto &i:CatalogItems()) if(i.id==title) { item=i; break; }
        if(!item) return {404,"Title not served"};
        std::lock_guard<std::mutex> lock(mu); auto &j=fingerprints[title];
        if(j&&j->state=="failed") { auto error=j->error; fingerprints.erase(title); return {500,error}; }
        if(!j||j->path!=item->path||j->size!=item->size||j->mtime!=item->mtime) {
            j=std::make_shared<FingerprintJob>(); j->path=item->path; j->size=item->size; j->mtime=item->mtime;
            auto *args=new FingerprintArgs{j,item->path,item->alias,title};
            try { StartThread(RunFingerprint,args); } catch(...) { delete args; fingerprints.erase(title); throw; }
        }
        if(j->state=="ready") return {200,JsonWriter().Str("title",title).Int("size",j->size).Str("content",j->content).Str("scheme",j->scheme).Done()};
        return {202,JsonWriter().Str("state","preparing").Int("hashed",j->hashed).Int("total",j->total).Done()};
    } catch(const std::exception &e) { return {500,e.what()}; }
}
PeerReply PeerCatalogPieces(const std::string &title,const std::string &client) {
    if(client.empty()||!LanHost(client)) return {403,"Fingerprints are for the local network"};
    std::string content;
    { std::lock_guard<std::mutex> lock(mu); auto it=fingerprints.find(title);
      if(it==fingerprints.end()||it->second->state!="ready"||it->second->scheme!="pieces") return {404,"No piece list for this title"};
      content=it->second->content; }
    auto body=ReadFileIfAny(StateDir()+"/pieces/"+content+".json",kPiecesLimit);
    if(body.empty()) return {404,"No piece list for this title"};
    return {200,body};
}
bool PeerFingerprintPath(const std::string &path,const std::string &title,std::string *content,std::string *scheme,std::string *doc,std::string *error) {
    try { std::atomic<uint64_t> hashed{0}, total{0}; *content=Fingerprint(Normalize(path),"",title,scheme,doc,&hashed,&total,[]{return false;}); return true; }
    catch(const std::exception &e) { *error=e.what(); return false; }
}
void PeerSyncCatalog() { SyncCatalogs(); }
void PeerSetCatalogUrl(const std::string &url) { std::lock_guard<std::mutex> lock(mu); catalog_url=url; }
} // namespace prospero
