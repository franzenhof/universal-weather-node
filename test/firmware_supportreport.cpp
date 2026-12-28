// Support report (src/support_report.cpp): no secret survives the redaction, the log tail, the Wi-Fi name masked in the log.
#include "Arduino.h"
#include "support_report.h"
#include "settings_backup.h"
#include <cassert>
#include <cstring>
#include <string>

static const char* const M = "S3CR3T";   // the marker every secret carries

int main()
{
    {   // every secret field of the one list (settings_backup.cpp), the network sensor keys, URLs with credentials, at any depth
        JsonDocument d;
        JsonObject set = d["settings"].to<JsonObject>();
        for (size_t i = 0; i < BACKUP_SECRET_COUNT; i++) set[BACKUP_SECRETS[i]] = std::string("x") + M;
        set["ns0k"] = M; set["ns3lk"] = M;
        set["wifissid"] = M; set["lat"] = M; set["lon"] = M; set["cwoppass"] = M; set["mqttuser"] = M; set["awkuser"] = M;
        set["nturl"] = std::string("https://ntfy.sh/") + M;
        set["ns1a"] = std::string("http://user:") + M + "@192.168.1.5/api?token=" + M + "&name=garden";
        set["influxurl"] = std::string("https://") + M + ":" + M + "@influx.example/api/v2/write?org=home&Password=" + M;
        set["updurl"] = std::string("https://example.org/v.json?apikey=") + M + "#top";
        set["devname"] = "Garten";
        set["mqttpass"] = "";   // not set: stays empty
        JsonArray a = d["nested"].to<JsonArray>();
        a.add<JsonObject>()["mqttpass"] = M;
        a.add(std::string("ftp://me:") + M + "@host/");
        assert(backupIsSecret("webadminpw") && backupIsSecret("ns2k") && backupIsSecret("ns2lk"));
        reportRedact(d.as<JsonVariant>());
        std::string txt;
        serializeJson(d, txt);
        assert(txt.find(M) == std::string::npos);
        assert(d["settings"]["webadminpw"] == "***" && d["settings"]["ns3lk"] == "***" && d["settings"]["lat"] == "***");
        assert(d["settings"]["mqttpass"] == "" && d["settings"]["devname"] == "Garten");
        assert(d["settings"]["ns1a"] == "http://192.168.1.5/api?token=&name=garden");
        assert(d["settings"]["updurl"] == "https://example.org/v.json?apikey=#top");
        assert(d["nested"][1] == "ftp://host/");
    }
    {   // the last lines of the log
        const char* log = "one\ntwo\nthree\n";
        assert(!strcmp(reportLogTail(log, strlen(log), 2), "two\nthree\n"));
        assert(!strcmp(reportLogTail(log, strlen(log), 9), log));
        const char* open = "one\ntwo";   // the last line without its end yet
        assert(!strcmp(reportLogTail(open, strlen(open), 1), "two"));
    }
    {   // the Wi-Fi name in the log
        char t[] = "WiFi: connected to 'HomeNet', IP x - back to 'HomeNet'";
        reportMaskWord(t, strlen(t), "HomeNet");
        assert(!strstr(t, "HomeNet") && strstr(t, "'*******'"));
        char u[] = "ab ab";
        reportMaskWord(u, strlen(u), "ab");   // too short to mask
        assert(!strcmp(u, "ab ab"));
    }
    puts("supportreport ok");
    return 0;
}
