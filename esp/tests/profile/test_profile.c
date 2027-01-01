// Host tests for main/net_profile.c. Only NVS, header access and inet_pton are substituted.
#include "net_profile.h"
#include <stdio.h>
#include <string.h>

struct nvs_fake { arm_profile_t data; size_t len; unsigned commits; arm_ports_t ports; size_t plen; };
esp_err_t nvs_get_blob(nvs_handle_t db, const char *key, void *buf, size_t *n) {
    if (!strcmp(key,"ports_v1") && db->plen && *n>=db->plen) {
        *n=db->plen; memcpy(buf,&db->ports,*n); return ESP_OK;
    }
    if (strcmp(key, "net_v3") || !db->len) return ESP_ERR_NVS_NOT_FOUND;
    if (*n < db->len) return ESP_ERR_INVALID_ARG;
    *n = db->len;
    memcpy(buf, &db->data, *n);
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t db, const char *key, const void *buf, size_t n) {
    if (!strcmp(key,"ports_v1") && n==sizeof(db->ports)) {
        db->plen=n; memcpy(&db->ports,buf,n); return ESP_OK;
    }
    if (strcmp(key, "net_v3") || n != sizeof(db->data)) return ESP_ERR_INVALID_ARG;
    db->len = n;
    memcpy(&db->data, buf, n);
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t db) {
    ++db->commits;
    return ESP_OK;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *key, char *dst, size_t cap) {
    const char *s = !strcmp(key, "Host") ? req->host : !strcmp(key, "Origin") ? req->origin : NULL;
    if (!s || strlen(s) >= cap) return ESP_ERR_INVALID_ARG;
    memcpy(dst, s, strlen(s) + 1);
    return ESP_OK;
}

static unsigned checks, failed;
static void check(bool success, int line, const char *details) {
    ++checks;
    if (!success) {
        ++failed;
        fprintf(stderr, "FAIL at line %d: %s\n", line, details);
    }
}
#define CHECK(expr) check((expr), __LINE__, #expr)
#define BODY(s) net_profile_parse_body((s), sizeof(s)-1, &p)
#define AUTO "\n\n\n\n\n\n"
#define LABEL63 "123456789012345678901234567890123456789012345678901234567890abc"

static void profiles(void) {
    arm_profile_t p, empty = {0}, loaded;
    memset(&p, 1, sizeof(p));
    net_profile_defaults(&p);
    CHECK(!memcmp(&empty, &p, sizeof(p)));
    CHECK(net_profile_valid(&p));
    CHECK(BODY(AUTO));
    CHECK(!memcmp(&empty, &p, sizeof(p)));
    CHECK(!BODY("\n\n\n\n\n"));
    CHECK(!BODY(AUTO "\n"));
    CHECK(!BODY(AUTO "arm.local\r"));
    CHECK(!BODY(AUTO "arm.local\0extra"));
    CHECK(!BODY(AUTO "arm.local\nextra"));
    CHECK(BODY(AUTO LABEL63 ".local"));
    CHECK(!BODY(AUTO LABEL63 "d.local"));
    CHECK(BODY(AUTO LABEL63 "." LABEL63));
    CHECK(!BODY(AUTO LABEL63 "." LABEL63 "d"));
    CHECK(BODY(AUTO "ARM.LOCAL"));
    CHECK(!strcmp(p.domain, "arm.local"));
    CHECK(BODY("192.168.31.20\n255.255.255.0\n\n\n\n\n"));
    CHECK(BODY("\n\n\n\nfd01::a\n\n"));
    CHECK(BODY("\n\n\n\n2001:DB8:1:2:3:4:5:6\n2001:db8:1:2::1\n"));
    CHECK(BODY("\n\n\n\nfc00::100\nfe80::1\n"));
    CHECK(BODY("192.168.31.20\n255.255.255.0\n192.168.31.1\n1.1.1.1\n2001:db8:4::2\nfe80::1\nArm.Example.Org"));
    CHECK(!strcmp(p.ip4,"192.168.31.20") && !strcmp(p.mask4,"255.255.255.0") &&
          !strcmp(p.gateway4,"192.168.31.1") && !strcmp(p.dns4,"1.1.1.1") &&
          !strcmp(p.ip6,"2001:db8:4::2") && !strcmp(p.gateway6,"fe80::1") &&
          !strcmp(p.domain,"arm.example.org"));
    struct nvs_fake db = {0};
    CHECK(net_profile_load(&db,&loaded)==ESP_OK && !memcmp(&loaded,&empty,sizeof(loaded)));
    CHECK(net_profile_save(&db,&p)==ESP_OK && db.commits==1);
    CHECK(net_profile_load(&db,&loaded)==ESP_OK && !memcmp(&loaded,&p,sizeof(loaded)));
    memset(loaded.ip6,'a',sizeof(loaded.ip6));
    CHECK(net_profile_save(&db,&loaded)==ESP_ERR_INVALID_ARG && db.commits==1);
    CHECK(net_profile_load(&db,&loaded)==ESP_OK && !memcmp(&loaded,&p,sizeof(loaded)));
    memset(db.data.domain, 'a', sizeof(db.data.domain));
    CHECK(net_profile_load(&db,&loaded)==ESP_ERR_INVALID_STATE && !memcmp(&loaded,&empty,sizeof(loaded)));
    --db.len;
    CHECK(net_profile_load(&db,&loaded)==ESP_ERR_INVALID_STATE && !memcmp(&loaded,&empty,sizeof(loaded)));
}

static void invalid_fields(void) {
    const char *bad[] = {
        "\n255.255.255.0\n\n\n\n\n", "\n\n10.0.0.1\n\n\n\n", "\n\n\n1.1.1.1\n\n\n",
        "10.0.0.1\n\n\n\n\n\n", "10.0.0.1\n255.0.255.0\n\n\n\n\n", "10.0.0.1\n0.0.0.0\n\n\n\n\n",
        "10.0.0.1\n255.255.255.255\n\n\n\n\n", "10.0.0.1\n255.255.255.0\n10.0.1.1\n\n\n\n",
        "10.0.0.1\n255.255.255.0\n10.0.0.1\n\n\n\n", "10.0.0.1\n255.255.255.0\n10.0.0.255\n\n\n\n",
        "10.0.0.1\n255.255.255.0\n10.0.0.0\n\n\n\n", "10.0.0.1\n255.255.255.0\n\n224.0.0.1\n\n\n",
        "10.0.0.0\n255.255.255.0\n\n\n\n\n", "10.0.0.255\n255.255.255.0\n\n\n\n\n",
        "010.0.0.8\n255.255.255.0\n\n\n\n\n", "10.8\n255.255.255.0\n\n\n\n\n",
        "10.0.0.256\n255.255.255.0\n\n\n\n\n", "10.0.0.4x\n255.255.255.0\n\n\n\n\n",
        "127.0.0.1\n255.255.255.0\n\n\n\n\n", "224.0.0.1\n255.255.255.0\n\n\n\n\n",
        "\n\n\n\n\nfe80::1\n", "\n\n\n\nfd01::8\nfd02::1\n", "\n\n\n\nfd01::8\nfd01::8\n",
        "\n\n\n\nfd01::8\nfe80::1%wlan0\n", "\n\n\n\nfd01::8\nff02::1\n",
        "\n\n\n\nfe80::1\n\n", "\n\n\n\n::1\n\n", "\n\n\n\n::\n\n", "\n\n\n\nff02::1\n\n",
        "\n\n\n\n4000::1\n\n", "\n\n\n\n::ffff:10.0.0.4\n\n", "\n\n\n\nfd01::8/64\n\n",
        "\n\n\n\n[fd01::8]\n\n", "\n\n\n\nfd01::8\"\n\n", "\n\n\n\nfd01::8::9\n\n",
        "\n\n\n\nfd01:2:3:4:5:6:7::8\n\n", "\n\n\n\nfd01:2:3:4:5:6:7:8:9\n\n",
        "\n\n\n\nfd01:2:3:4:5:6:7\n\n", "\n\n\n\nfd01::00008\n\n",
        AUTO "arm", AUTO "arm.home.local", AUTO "arm..com", AUTO "arm.local.", AUTO "arm_1.local",
        AUTO "arm-.local", AUTO "-arm.local", AUTO "arm.123", AUTO "192.168.31.10",
        AUTO "https://arm.local", AUTO "arm.local:443", AUTO "arm.local/path"
    };
    arm_profile_t p;
    for (size_t i=0; i<sizeof(bad)/sizeof(*bad); ++i)
        check(!net_profile_parse_body(bad[i],strlen(bad[i]),&p),__LINE__,bad[i]);
}

static void origins(void) {
    const arm_addrs_t station = {
        .ip4="192.168.31.20", .ip6={"FE80::BEEF", "2001:db8:4::2", "FD01::8"}, .n6=3,
        .mdns="arm.local", .factory_mdns="dummy-aabbcc.local", .domain="arm.example.org"
    };
    char dest[160];
    CHECK(net_redirect("arm.local",&station,80,443,dest)&&!strcmp(dest,"https://arm.local/"));
    CHECK(net_redirect("arm.local:80",&station,80,443,dest));
    CHECK(net_redirect("[2001:db8:4::2]:7080",&station,7080,7443,dest)&&!strcmp(dest,"https://[2001:db8:4::2]:7443/"));
    CHECK(net_redirect("192.168.31.20:8080",&station,8080,8443,dest)&&!strcmp(dest,"https://192.168.31.20:8443/"));
    CHECK(net_redirect("arm.example.org:7080",&station,7080,443,dest)&&!strcmp(dest,"https://arm.example.org/"));
    CHECK(!net_redirect("evil.example.org",&station,80,443,dest));
    CHECK(!net_redirect("arm.local:7080",&station,80,443,dest));
    CHECK(!net_redirect("arm.local",&station,7080,7443,dest));
    CHECK(!net_redirect("arm.local\r\n",&station,80,443,dest));
    httpd_req_t secure={"[fd01::8]:7443","https://[fd01:0::8]:7443"};
    CHECK(net_request_origin_valid(&secure,&station,7443));
    CHECK(!net_request_origin_valid(&secure,&station,443));
    secure.origin="https://[fd01::8]";
    CHECK(!net_request_origin_valid(&secure,&station,7443));
    secure.host="arm.local:65535";secure.origin="https://ARM.local:65535";
    CHECK(net_request_origin_valid(&secure,&station,65535));
    secure.host="arm.local:65536";
    CHECK(!net_request_origin_valid(&secure,&station,65535));
    struct nvs_fake db={0};
    arm_ports_t p,q;
    CHECK(ports_load(&db,&p)==ESP_OK&&p.http==7080&&p.https==7443&&p.http_on&&p.https_on);
    const char *bad[]={"1\n1\n80\n7443","0\n1\n7080\n443","1\n1\n7443\n7443","2\n1\n1\n2","1\n1\n0\n2",
        "1\n0\n65536\n1","1\n0\n0002\n3","1\n1\n1\n2\n","1\n0\n1\n-3","1\n0\n20\n+30","1\n1\n300\n2x"};
    for(size_t i=0;i<sizeof(bad)/sizeof(*bad);i++)CHECK(!ports_parse(bad[i],strlen(bad[i]),&q));
    CHECK(ports_parse("0\n1\n1\n65535",11,&q)&&!q.http_on&&q.https_on&&q.https==65535);
    CHECK(ports_save(&db,&q)==ESP_OK&&db.commits==1);
    CHECK(ports_load(&db,&p)==ESP_OK&&!memcmp(&p,&q,sizeof(p)));
    CHECK(ports_parse("0\n0\n7080\n7443",13,&q)&&!q.http_on&&!q.https_on);
    CHECK(ports_parse("1\n0\n7080\n7443",13,&q)&&q.http_on&&!q.https_on);
    db.ports.http=443;
    CHECK(ports_load(&db,&q)==ESP_ERR_INVALID_STATE&&!q.http_on&&!q.https_on);
    const struct { bool allow; const char *host, *origin; } cases[] = {
        {true,"192.168.31.20","https://192.168.31.20:443"},
        {true,"[2001:db8:4::2]:443","https://[2001:0DB8:4:0:0:0:0:2]"},
        {true,"[fe80::beef]","https://[fe80::beef]"},
        {true,"[FD01::8]","https://[fd01::8]:443"},
        {true,"arm.local:443","https://ARM.local"},
        {true,"DUMMY-AABBCC.LOCAL","https://dummy-aabbcc.local"},
        {true,"Arm.Example.Org","https://arm.example.org"},
        {false,"arm.local","https://dummy-aabbcc.local"},
        {false,"arm.local","https://192.168.31.20"},
        {false,"[fd01::8]","https://[fe80::beef]"},
        {false,"arm.local","http://arm.local"},
        {false,"arm.local","https://arm.local/"},
        {false,"arm.local","https://a@arm.local"},
        {false,"arm.local","https://arm.local:444"},
        {false,"arm.local:4430","https://arm.local"},
        {false,"evil.local","https://evil.local"},
        {false,"[arm.local]","https://arm.local"},
        {false,"192.168.31.20","https://[192.168.31.20]"},
        {false,"192.168.31.21","https://192.168.31.21"},
        {false,"[fd01::9]","https://[fd01::9]"},
        {false,"[fd01::8]","https://fd01::8"},
        {false,"fd01::8","https://[fd01::8]"},
        {false,"[fd01::8","https://[fd01::8]"},
        {false,"[fd01::8]]","https://[fd01::8]"},
        {false,"[fd01::8]:443x","https://[fd01::8]"},
        {false,"[fd01::8]","https://[fd01::8]:80"},
        {false,"[fe80::beef%3]","https://[fe80::beef%3]"},
        {false,NULL,"https://arm.local"},
        {false,"arm.local",NULL}
    };
    for (size_t i=0; i<sizeof(cases)/sizeof(*cases); ++i) {
        httpd_req_t r = {cases[i].host,cases[i].origin};
        check(net_request_origin_valid(&r,&station,443)==cases[i].allow,__LINE__,r.origin ? r.origin : "missing Origin");
    }
}

int main(void) {
    profiles();
    invalid_fields();
    origins();
    printf("Network profile: %u checks, %u failures\n", checks, failed);
    return failed ? 1 : 0;
}
