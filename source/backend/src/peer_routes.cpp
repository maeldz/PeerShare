// C++20, peer_routes.cpp — PS5 LAN sharing API: catalog, discovery, downloads; binary chunks remain bounded.
#include "peer_routes.hpp"
#include "peer_transfer.hpp"
#include "json_value.hpp"
#include "json_writer.hpp"
#include <charconv>
#include <pthread.h>
#include <unistd.h>
namespace prospero {
namespace {
JsonValue Body(const HttpRequest &r) { JsonValue j; JsonValue::Parse(r.body,&j); return j; }
HttpResponse Reply(PeerReply reply) {
    HttpResponse r;
    r.status=reply.status;
    r.content_type=reply.binary?"application/octet-stream":"application/json";
    // 200 and 202 (still preparing) carry their own JSON; anything else is an error message.
    r.body=reply.status==200||reply.status==202?std::move(reply.body):JsonWriter().Str("error",reply.body).Done();
    r.extra_headers["Cache-Control"]="no-store";
    return r;
}
bool Number(const std::string &s,uint64_t *n) {
    if(s.empty())return false;
    auto result=std::from_chars(s.data(),s.data()+s.size(),*n);
    return result.ec==std::errc()&&result.ptr==s.data()+s.size();
}
}
void RegisterPeerRoutes(HttpServer *server,const Config &cfg) {
    PeerInit(cfg.root_dir);
    PeerResumeInterrupted();
    // Picks up catalog changes from the repository even when nobody opens the app, so
    // this console serves what was approved since. Discovery also syncs, right away.
    { pthread_t tid; pthread_create(&tid,nullptr,[](void *)->void *{
        sleep(30); for(;;) { PeerSyncCatalog(); sleep(600); } return nullptr; },nullptr); pthread_detach(tid); }
    server->Route("GET","/api/peer/status",[](const HttpRequest &){return HttpResponse::Json(PeerStatus());});
    server->Route("POST","/api/peer/share",[](const HttpRequest &r){
        std::string error;if(!PeerShare(Body(r).GetString("path"),&error))return HttpResponse::Json(JsonWriter().Str("error",error).Done(),400);
        return HttpResponse::Json(PeerStatus());
    });
    server->Route("POST","/api/peer/share/stop",[](const HttpRequest &){PeerStopShare();return HttpResponse::Json(PeerStatus());});
    server->Route("GET","/api/peer/manifest",[](const HttpRequest &r){return Reply(PeerManifest(r.Query("code")));});
    server->Route("GET","/api/peer/chunk",[](const HttpRequest &r){
        uint64_t index=0,offset=0;
        if(!Number(r.Query("index"),&index)||!Number(r.Query("offset"),&offset))return HttpResponse::Error("Invalid chunk coordinates");
        return Reply(PeerChunk(r.Query("code"),index,offset));
    });
    server->Route("POST","/api/peer/receive",[](const HttpRequest &r){
        auto j=Body(r);std::string error;auto port=j.GetInt("port",7173);
        if(port<1||port>65535)return HttpResponse::Error("Invalid port");
        if(!PeerReceive(j.GetString("host"),port,j.GetString("code"),j.GetString("folder"),&error))return HttpResponse::Json(JsonWriter().Str("error",error).Done(),400);
        return HttpResponse::Json(PeerStatus());
    });
    // Served to the LAN without a code: every title of this console that the catalog lists.
    server->Route("GET","/api/peer/catalog",[](const HttpRequest &r){return Reply(PeerCatalog(r.Query("all")=="1"?r.client:""));});
    server->Route("GET","/api/peer/catalog/manifest",[](const HttpRequest &r){return Reply(PeerCatalogManifest(r.Query("title"),r.Query("all")=="1"?r.client:""));});
    server->Route("GET","/api/peer/catalog/chunk",[](const HttpRequest &r){
        uint64_t index=0,offset=0;
        if(!Number(r.Query("index"),&index)||!Number(r.Query("offset"),&offset))return HttpResponse::Error("Invalid chunk coordinates");
        return Reply(PeerCatalogChunk(r.Query("title"),index,offset,r.client));
    });
    server->Route("GET","/api/peer/catalog/fingerprint",[](const HttpRequest &r){return Reply(PeerCatalogFingerprint(r.Query("title"),r.client));});
    server->Route("GET","/api/peer/catalog/pieces",[](const HttpRequest &r){return Reply(PeerCatalogPieces(r.Query("title"),r.client));});
    server->Route("GET","/api/peer/catalog/icon",[](const HttpRequest &r){
        auto resp=Reply(PeerCatalogIcon(r.Query("title")));
        if(resp.status==200){resp.content_type="image/png";resp.extra_headers["Cache-Control"]="max-age=3600";}
        return resp;
    });
    server->Route("POST","/api/peer/queue/remove",[](const HttpRequest &r){
        if(!PeerQueueRemove(Body(r).GetString("title")))return HttpResponse::Json(JsonWriter().Str("error","Not in the queue").Done(),404);
        return HttpResponse::Json(PeerStatus());
    });
    server->Route("POST","/api/peer/history/clear",[](const HttpRequest &){PeerClearHistory();return HttpResponse::Json(PeerStatus());});
    server->Route("POST","/api/peer/discover",[](const HttpRequest &r){
        std::vector<std::string> hosts;
        for(const auto &h:Body(r).Get("hosts").items()) if(h.IsString()&&hosts.size()<16) hosts.push_back(h.str());
        return HttpResponse::Json(PeerDiscover(hosts));
    });
    server->Route("POST","/api/peer/download",[](const HttpRequest &r){
        auto j=Body(r);std::string error;auto port=j.GetInt("port",7173);
        if(port<1||port>65535)return HttpResponse::Error("Invalid port");
        auto size=j.GetNumber("size",0);
        std::vector<std::string> hosts;
        for(const auto &h:j.Get("hosts").items()) if(h.IsString()&&hosts.size()<8) hosts.push_back(h.str());
        if(!PeerDownload(j.GetString("host"),port,j.GetString("title"),&error,j.GetString("name"),size>0?static_cast<uint64_t>(size):0,hosts))return HttpResponse::Json(JsonWriter().Str("error",error).Done(),400);
        return HttpResponse::Json(PeerStatus());
    });
    // A newly loaded PeerShare calls this on 127.0.0.1 before listening, so it replaces the running
    // one instead of sharing the port with it (the listener sets SO_REUSEPORT).
    server->Route("POST","/api/peer/quit",[](const HttpRequest &){
        pthread_t tid; pthread_create(&tid,nullptr,[](void *)->void *{usleep(300000);_exit(0);},nullptr); pthread_detach(tid);
        return HttpResponse::Json("{\"ok\":true}");
    });
    server->Route("POST","/api/peer/control",[](const HttpRequest &r){
        std::string error;if(!PeerControl(Body(r).GetString("action"),&error))return HttpResponse::Json(JsonWriter().Str("error",error).Done(),409);
        return HttpResponse::Json(PeerStatus());
    });
}
}
