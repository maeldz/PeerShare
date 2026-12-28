// C++20/macOS — host adapter around the real PS5 peer engine for wire-compatibility tests.
#include "peer_transfer.hpp"
#include "downloader_http.hpp"
#include "json_value.hpp"
#include "json_writer.hpp"
#include <curl/curl.h>
#include <chrono>
#include <iostream>
#include <sys/statvfs.h>
#include <thread>
namespace prospero {
void InstallCrashStack() {}
bool IsKernelUnsafePath(const std::string &p) { return p.starts_with("/dev"); }
bool IsProtectedNativeRoot(const std::string &) { return false; }
bool CheckFreeSpaceAtDirectory(const std::string &p,uint64_t size,uint64_t *available,std::string *) {
    struct statvfs st{};if(statvfs(p.c_str(),&st))return false;*available=st.f_bavail*st.f_frsize;return *available>=size;
}
struct Call { const DlSink *sink; const std::function<bool()> *cancel; };
static size_t Write(char *data,size_t size,size_t count,void *opaque) {
    auto *call=static_cast<Call *>(opaque);size_t n=size*count;
    if((*call->cancel)())return 0;return (*call->sink)(reinterpret_cast<unsigned char *>(data),n)?n:0;
}
bool DlStream(const std::string &url,const std::vector<DlHeader> &,const DlSink &sink,
              const std::function<bool()> &cancel,DlResponse *response,bool follow_redirects) {
    CURL *h=curl_easy_init();if(!h)return false;Call call{&sink,&cancel};
    curl_easy_setopt(h,CURLOPT_URL,url.c_str());curl_easy_setopt(h,CURLOPT_PROXY,"");
    curl_easy_setopt(h,CURLOPT_FOLLOWLOCATION,follow_redirects?1L:0L);
    curl_easy_setopt(h,CURLOPT_TIMEOUT,30L);curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,Write);curl_easy_setopt(h,CURLOPT_WRITEDATA,&call);
    auto rc=curl_easy_perform(h);curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&response->status);curl_easy_cleanup(h);return rc==CURLE_OK;
}
// No ShadowMount+ on the host: game lists come back empty.
bool DlRequest(const std::string &,const std::string &,const std::vector<DlHeader> &,const std::string &,const std::string &,DlResponse *out) { out->error="no ShadowMount+ on this host"; return false; }
}
using namespace prospero;
static JsonValue Status() {JsonValue j;JsonValue::Parse(PeerStatus(),&j);return j;}
int main(int argc,char **argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);std::string error;
    if(argc==4&&std::string(argv[1])=="share") {
        PeerSetShadowMountUrl("");PeerInit(argv[3]);if(!PeerShare(argv[2],&error)){std::cerr<<error;return 1;}
        for(;;) {auto s=Status().Get("share");if(s.GetString("state")=="ready"){std::cout<<s.GetString("code")<<std::endl;break;}if(s.GetString("state")=="failed"){std::cerr<<s.GetString("error");return 1;}std::this_thread::sleep_for(std::chrono::milliseconds(10));}
        std::string line;
        while(std::getline(std::cin,line)) {
            JsonValue j;if(!JsonValue::Parse(line,&j))return 1;
            auto reply=j.GetString("kind")=="manifest"?PeerManifest(j.GetString("code")):PeerChunk(j.GetString("code"),j.GetInt("index"),j.GetInt("offset"));
            std::cout<<JsonWriter().Int("status",reply.status).Int("size",reply.body.size()).Done()<<'\n';
            std::cout.write(reply.body.data(),reply.body.size());std::cout.flush();
        }
        PeerStopShare();return 0;
    }
    if(argc==7&&std::string(argv[1])=="receive") {
        PeerSetShadowMountUrl("");PeerInit(argv[6]);if(!PeerReceive(argv[2],std::stoi(argv[3]),argv[4],argv[5],&error)){std::cerr<<error;return 1;}
        for(int i=0;i<6000;i++) {
            auto s=Status().Get("receive");auto state=s.GetString("state");
            if(state=="done"){std::cout<<s.GetString("folder")<<std::endl;return 0;}
            if(state=="failed"){std::cerr<<s.GetString("error");return 1;}
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::cerr<<"Timed out";return 1;
    }
    std::cerr<<"Invalid test adapter arguments";return 2;
}
