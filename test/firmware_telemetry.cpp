#include "lsensors.h"
#include "heltec_board.h"
#include "json_payload.h"
#include "globals.h"
#include "board_io.h"
#include "rf_sensors.h"
#include "sources.h"
#include "derived.h"
#include "wx_upload.h"
#include "loxone.h"
#include "series.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

extern WxDailyStats hostDailyStats;   // test/host/runtime.cpp

int main()
{
    gCfg.pcbVersion=20; gBoard.pcb=true;   // PCB v2.0
    gCfg.lipoEn=gCfg.debugMode=gCfg.uvEn=gCfg.uvIndexEn=gCfg.auxAinEn=gCfg.auxPulseEn=1;
    gCfg.heaterMode=gCfg.fanMode=2;gCfg.tachoEn=gCfg.veDirectEn=1;
    boardThPresent = boardPressPresent = true;bus1Count=3;
    windSpeedMs=7.123456f;windGustMs=12.34567f;
    rainMM=.2f;rainRateMmH=2.412345f;rainMMSinceStart=8123.4f;
    windDirection=338;batteryVolt=4.12f;cpuTemperature=42.3f;
    boardTempC=23.45678f;boardPressAbs=950.1234f;boardHumidity=49.56789f;
    for(int i=0;i<3;i++) bus1Temps[i]=10.5f+2*i;
    gIo.uvSensorVolts=2.456f;gIo.uvIndex=5.67f;gIo.uvIndexCalibrated=true;
    gIo.auxAinV=4.321f;gIo.auxPulsesCycle=1234;gIo.auxPulsesTotal=12345678;
    gIo.heaterOn=gIo.fanOn=true;gIo.heaterDuty=60;gIo.fanDuty=100;
    gIo.fanRpm=2950;gIo.veValid=true;
    gIo.ve={13.28f,-1.23f,37.5f,45.0f,.12f,NAN,.31f,3,0};
    srcUpdateCycle();
    JsonDocument doc;buildJsonPayload(doc);
    size_t n=measureJson(doc);
    assert(n>1024);
    std::vector<char> buf(n+1);
    assert(serializeJson(doc,buf.data(),buf.size())==n);
    JsonDocument parsed;
    assert(!deserializeJson(parsed,buf.data(),n));
    assert(parsed["victron"]["batteryV"].as<float>()==gIo.ve.battV);
    assert(parsed["status"]["pcbRev"].as<int>()==20);
    assert(std::string(parsed["status"]["board"].as<const char*>())=="V4" && parsed["status"]["boardFem"].isNull());   // FEM not detected in the host build
    assert(parsed["uvIndex"].as<float>()==gIo.uvIndex);
    assert(parsed["cpuTemp"].as<float>()==42.3f && parsed["resetReason"].as<std::string>()=="unknown");
    gCfg.debugMode=0;buildJsonPayload(doc);   // CPU temperature and restart cause also without debug mode
    assert(doc["cpuTemp"].as<float>()==42.3f && !doc["resetReason"].isNull() && doc["freeHeapKiB"].isNull());
    gCfg.debugMode=1;
    // wireless sensors: only with rfEn, only the groups the sensor sent
    buildJsonPayload(doc);
    assert(doc["rfSensors"].isNull());
    gCfg.rfEn=1;
    RfSensorReading& r=gRfSensors[0];
    r.used=true;r.id=0x2A5B;r.type=1;r.rssi=-71.4f;r.lastMs=millis();r.batteryOk=false;r.tempMs=r.humMs=r.windMs=r.rainMs=r.uvMs=r.lightMs=millis();
    r.hasTemp=r.hasHumidity=r.hasWind=r.hasRain=r.hasUv=r.hasLight=true;
    r.tempC=4.5f;r.humidity=88;r.windAvgMs=3.1f;r.windGustMs=6.2f;r.windDirDeg=247.4f;r.rainTotalMm=123.4f;r.uvIndex=1.2f;r.lightLux=5321.6f;
    buildJsonPayload(doc);
    JsonObject rf=doc["rfSensors"][0];
    assert(rf["id"].as<std::string>()=="00002A5B" && rf["rssi"].as<int>()==-71 && rf["batteryOk"].as<bool>()==false);
    assert(rf["temp"].as<float>()==4.5f && rf["humidityPct"].as<int>()==88 && rf["windDirDeg"].as<int>()==247);
    assert(rf["lightLux"].as<long>()==5322 && !rf["rainTotal"].isNull() && doc["rfSensors"].size()==1);
    // value sources: Auto keeps the board BME280, explicit wireless 1 takes the sensor
    srcUpdateCycle();buildJsonPayload(doc);
    assert(doc["sources"]["tempHum"].as<std::string>()=="board" && doc["sources"]["light"].as<std::string>()=="radio:00002A5B");
    assert(doc["lightLux"].as<float>()==5321.6f && doc["radioBatteryLow"].as<bool>());
    {   // Loxone UDP lines from the real payload: names match the JSON keys
        std::vector<std::string> lx;
        int n=loxoneLines(doc,"",[](const char* l,size_t,void* c){static_cast<std::vector<std::string>*>(c)->push_back(l);},&lx);
        auto has=[&](const char* line){for(auto& l:lx) if(l==line) return true; return false;};
        auto hasName=[&](const std::string& nm){for(auto& l:lx) if(l.compare(0,nm.size()+1,nm+"=")==0) return true; return false;};
        assert(n==(int)lx.size() && n>40);
        assert(has("rf00002A5B_temp=4.5") && has("rf00002A5B_humidity=88") && has("rf00002A5B_battery=0") && has("rf00002A5B_rssi=-71") && hasName("rf00002A5B_age"));
        assert(has("radioBatteryLow=1") && has("rf00002A5B_windDirDeg=247") && has("warnFrost=0") && has("ds18b20_1=10.5") && has("ds18b20_3=14.5"));
        assert(hasName("temp") && hasName("pressureQnh") && hasName("cpuTemp") && hasName("victronBatteryV") && hasName("fanRpm") &&
               hasName("heaterOn") && hasName("auxPulsesTotal") && !hasName("resetReason") && !hasName("windUnit") && !hasName("apiVersion"));
    }
    {   // a ★ sensor (logical sensor, lsensors.h): rfSensors[] gains sensor (key), internalId, name; Loxone uses the key
        gLogicalSensors = LogicalSensorTable();
        const int e = lsAdd(gLogicalSensors, 0x2A5B, "Garten S\xC3\xBC" "d", lsRandom);
        assert(e == 0 && lsSetCustomId(gLogicalSensors, 0, "garten"));
        buildJsonPayload(doc);
        JsonObject o = doc["rfSensors"][0];
        assert(o["id"].as<std::string>() == "00002A5B" && o["customId"].as<std::string>() == "garten");
        assert(o["internalId"].as<std::string>() == gLogicalSensors.s[0].internalId && o["internalId"].as<std::string>() != "garten" && o["displayName"].as<std::string>() == "Garten S\xC3\xBC" "d");
        assert(o["reception"].isNull() && o["receptionPoor"].is<bool>() && !o["receptionPoor"].as<bool>());   // ★: present, rate unknown yet
        assert(o["idCollision"].is<bool>() && !o["idCollision"].as<bool>());
        std::vector<std::string> lx;
        loxoneLines(doc, "", [](const char* l, size_t, void* c) { static_cast<std::vector<std::string>*>(c)->push_back(l); }, &lx);
        bool key = false, radio = false;
        for (auto& l : lx) { key |= l == "garten_temp=4.5"; radio |= l.compare(0, 9, "00002A5B_") == 0; }
        assert(key && !radio);
        gLogicalSensors = LogicalSensorTable();
        buildJsonPayload(doc);
        assert(doc["rfSensors"][0]["customId"].isNull() && doc["rfSensors"][0]["internalId"].isNull());   // received only again
        assert(doc["rfSensors"][0]["receptionPoor"].isNull() && doc["rfSensors"][0]["idCollision"].isNull());   // the reception watchdog is for ★ sensors only
    }
    gCfg.srcSel[SG_AIR]=SRC_RF1;srcUpdateCycle();buildJsonPayload(doc);
    assert(doc["temp"].as<float>()==4.5f && doc["humidityPct"].as<float>()==88 && !doc["pressureQnh"].isNull());
    gCfg.srcSel[SG_AIR]=SRC_OFF;srcUpdateCycle();buildJsonPayload(doc);
    assert(doc["temp"].isNull() && doc["sources"]["tempHum"].as<std::string>()=="none");
    // rain: only increases of the selected source reach the running total
    gCfg.rainEn=1;gCfg.srcSel[SG_RAIN]=SRC_AUTO;float before=rainMMSinceStart;
    srcBoardRain(0.2f);srcRfPacket(0,false,1.0f);
    assert(rainMMSinceStart-before>0.19f && rainMMSinceStart-before<0.21f);
    gCfg.srcSel[SG_RAIN]=SRC_RF1;before=rainMMSinceStart;
    srcBoardRain(0.2f);srcRfPacket(0,false,1.0f);
    assert(rainMMSinceStart-before>0.99f && rainMMSinceStart-before<1.01f);
    gCfg.srcSel[SG_AIR]=gCfg.srcSel[SG_RAIN]=SRC_AUTO;
    gRfSensors[1].used=true;gRfSensors[1].id=0x99;   // a thermo-only sensor: no weather groups
    buildJsonPayload(doc);
    assert(doc["rfSensors"].size()==2 && doc["rfSensors"][1]["windSpeed"].isNull());
    // Fine Offset extras: model, WH31 channel, soil moisture, lightning
    assert(doc["rfSensors"][0]["model"].isNull() && doc["rfSensors"][0]["channel"].isNull());
    assert(doc["rfSensors"][0]["supercapV"].isNull() && doc["rfSensors"][1]["supercapV"].isNull());   // only WS85/WS90
    gRfSensors[1].proto=RF_PROTO_FINEOFFSET;gRfSensors[1].model="WH31";gRfSensors[1].channel=3;
    gRfSensors[1].hasMoisture=true;gRfSensors[1].moisturePct=36;
    gRfSensors[1].hasLightning=true;gRfSensors[1].lightningCount=7;gRfSensors[1].lightningKm=0;
    buildJsonPayload(doc);
    {
        JsonObject fo=doc["rfSensors"][1];
        assert(fo["protocol"].as<std::string>()=="Fine Offset" && fo["model"].as<std::string>()=="WH31" && fo["channel"].as<int>()==3);
        assert(fo["soilMoisturePct"].as<int>()==36 && fo["lightningCount"].as<int>()==7 && fo["lightningDistKm"].isNull());
        assert(fo["supercapV"].isNull());
        gRfSensors[1].hasSupercap=true;gRfSensors[1].supercapV=3.84f;buildJsonPayload(doc);
        assert(fabs(doc["rfSensors"][1]["supercapV"].as<float>()-3.8f)<0.01f);
        gRfSensors[1].hasSupercap=false;
        gRfSensors[1].lightningKm=12;buildJsonPayload(doc);
        assert(doc["rfSensors"][1]["lightningDistKm"].as<int>()==12);
    }
    // Fine Offset air quality / leak / leaf wetness / EC / pressure: keys only when sent
    {
        JsonObject fo=doc["rfSensors"][1];
        assert(fo["pm25"].isNull() && fo["co2Ppm"].isNull() && fo["leak"].isNull() && fo["pressure"].isNull() &&
               fo["leafWetnessPct"].isNull() && fo["conductivityUsCm"].isNull() && fo["externalPower"].isNull());
        RfSensorReading& r=gRfSensors[1];
        r.hasPm25=r.hasPm10=r.hasPm1=r.hasPm4=r.hasCo2=true;r.pm25=5.04f;r.pm10=5.66f;r.pm1=4.2f;r.pm4=5.4f;r.co2Ppm=779;
        r.hasLeak=true;r.leak=true;r.leakHighSensitivity=false;r.leakRaw=267;
        r.hasLeafWetness=true;r.leafWetnessPct=39;r.hasConductivity=true;r.conductivityUsCm=643.4f;
        r.hasPressure=true;r.pressureHpa=1001.74f;
        int units=gCfg.unitSystem;gCfg.unitSystem=0;
        buildJsonPayload(doc);
        fo=doc["rfSensors"][1];
        assert(fabs(fo["pm25"].as<float>()-5.0f)<0.001f && fabs(fo["pm10"].as<float>()-5.7f)<0.001f && fo["pm10Estimated"].isNull());
        assert(fabs(fo["pm1"].as<float>()-4.2f)<0.001f && fabs(fo["pm4"].as<float>()-5.4f)<0.001f && fo["co2Ppm"].as<int>()==779);
        assert(fo["leak"].as<bool>()==true && fo["leakHighSensitivity"].as<bool>()==false && fo["leakRaw"].as<int>()==267);
        assert(fo["leafWetnessPct"].as<int>()==39 && fo["conductivityUsCm"].as<long>()==643 && fo["externalPower"].isNull());
        assert(fabs(fo["pressure"].as<float>()-1001.7f)<0.001f);
        r.pm10Estimated=true;r.extPower=true;gCfg.unitSystem=1;
        buildJsonPayload(doc);
        fo=doc["rfSensors"][1];
        assert(fo["pm10Estimated"].as<bool>() && fo["externalPower"].as<bool>());
        assert(fabs(fo["pressure"].as<float>()-29.58f)<0.001f);                       // inHg, like the node's pressure
        gCfg.unitSystem=units;
        r.hasPm25=r.hasPm10=r.hasPm1=r.hasPm4=r.hasCo2=r.hasLeak=r.hasLeafWetness=r.hasConductivity=r.hasPressure=false;
        r.pm10Estimated=r.extPower=false;
    }
    // per-value freshness: the station keeps sending wind, the temperature/
    // humidity part fails -> after 5 min only temperature/humidity drop out
    gCfg.srcSel[SG_AIR]=SRC_RF1;gCfg.srcSel[SG_WIND]=SRC_RF1;gCfg.windEn=0;
    srcUpdateCycle();assert(gSrc.tempValid && gSrc.humValid && srcIsRadio(SG_WIND));
    delay(SRC_RF_FRESH_MS+1000);
    r.windMs=r.lastMs=millis();                       // only wind packets arrived meanwhile
    srcUpdateCycle();buildJsonPayload(doc);
    assert(!gSrc.tempValid && !gSrc.humValid && srcIsRadio(SG_WIND) && !srcActive(SG_AIR));
    assert(doc["temp"].isNull() && doc["sources"]["tempHum"].as<std::string>()=="none");
    JsonArray st=doc["rfSensors"][0]["stale"];
    assert(!st.isNull() && st[0].as<std::string>()=="temp" && st[1].as<std::string>()=="humidity");
    gCfg.srcSel[SG_AIR]=SRC_AUTO;srcUpdateCycle();   // Auto falls back to the board BME280
    assert(gSrc.tempValid && srcResolve(SG_AIR)==SRC_IS_BOARD);
    gCfg.srcSel[SG_WIND]=SRC_AUTO;
    gCfg.rfEn=0;
    gCfg.uvEn=gCfg.auxAinEn=gCfg.auxPulseEn=0;gCfg.wind2Mode=2;
    srcUpdateCycle();buildJsonPayload(doc);
    assert(doc["wind2"].isNull());                    // no accepted wind 2 sample this cycle: left out
    gIo.wind2Valid=true;buildJsonPayload(doc);
    assert(!doc["wind2"].isNull() && doc["uvIndex"].isNull());

    // VPD from the selected temperature/humidity (BME280: 23.46 C / 49.6 %)
    assert(gSrc.tempValid && gSrc.humValid);
    assert(doc["vpdUnit"].as<std::string>()=="kPa");
    assert(fabs(doc["vpd"].as<float>()-vpdKpa(gSrc.tempC,gSrc.humidity))<0.006f && doc["vpd"].as<float>()>1.4f);
    boardThPresent = boardPressPresent = false;srcUpdateCycle();buildJsonPayload(doc);   // no temperature/humidity: no VPD
    assert(doc["vpd"].isNull() && doc["vpdUnit"].isNull());
    boardThPresent = boardPressPresent = true;srcUpdateCycle();

    // rain today / week / month / year: only once the clock is known, same unit as rainToday
    gCfg.rainEn=1;srcUpdateCycle();buildJsonPayload(doc);
    assert(doc["rainToday"].isNull() && doc["rainWeek"].isNull() && doc["rainMonth"].isNull() && doc["rainYear"].isNull());
    hostDailyStats.valid=true;hostDailyStats.rainTodayMm=1.2f;
    hostDailyStats.rainWeekMm=5.4f;hostDailyStats.rainMonthMm=25.4f;hostDailyStats.rainYearMm=508.0f;
    buildJsonPayload(doc);
    assert(doc["rainToday"].as<float>()==1.2f && doc["rainWeek"].as<float>()==5.4f);
    assert(doc["rainMonth"].as<float>()==25.4f && doc["rainYear"].as<float>()==508.0f);
    gCfg.unitSystem=1;buildJsonPayload(doc);
    assert(fabs(doc["rainMonth"].as<float>()-1.0f)<1e-5f && fabs(doc["rainYear"].as<float>()-20.0f)<1e-4f);
    assert(doc["rainUnit"].as<std::string>()=="in");
    gCfg.unitSystem=0;hostDailyStats=WxDailyStats{};

    // custom series (series.h): "series" keyed by slot number, the last cycle's value, null without one
    buildJsonPayload(doc);
    assert(doc["series"].isNull());   // none defined
    {
        SeriesDef* d=seriesDefs();
        strcpy(d[2].name,"Hochbeet");strcpy(d[2].sensorInternalId,"L3F9A2C");d[2].field=SF_MOIST;
        strcpy(d[31].name,"Fühler");d[31].field=SF_DS1;seriesSetAgg(d[31],SA_MAX);
        strcpy(d[4].name,"Blitze");strcpy(d[4].sensorInternalId,"L3F9A2C");d[4].field=SF_STRIKES;
        float v[SERIES_MAX]={};bool ok[SERIES_MAX]={};
        v[2]=41.4f;ok[2]=true;v[31]=21.46f;ok[31]=true;   // slot 5: no value this cycle
        seriesSetNow(v,ok);
        buildJsonPayload(doc);
        JsonArray sa=doc["series"];
        assert(sa.size()==3 && sa[0]["slot"]==3 && sa[1]["slot"]==5 && sa[2]["slot"]==32);   // defined slots in order
        JsonObject s3=sa[0],s5=sa[1],s32=sa[2];
        assert(s3["name"].as<std::string>()=="Hochbeet" && s3["sensor"].as<std::string>()=="L3F9A2C" && s3["field"].as<std::string>()=="moist");
        assert(s3["agg"].as<std::string>()=="mean" && s3["unit"].as<std::string>()=="%" && s3["value"].as<float>()==41.0f);
        assert(s32["sensor"].isNull() && s32["agg"].as<std::string>()=="max" && s32["unit"].as<std::string>()=="\xC2\xB0" "C" && fabs(s32["value"].as<float>()-21.5f)<1e-4f);
        assert(s5["agg"].as<std::string>()=="sum" && s5["unit"].isNull());
        {std::string js;serializeJson(s5,js);assert(js.find("\"value\":null")!=std::string::npos);}
        gCfg.unitSystem=1;buildJsonPayload(doc);   // temperatures in the device units
        assert(fabs(doc["series"][2]["value"].as<float>()-70.6f)<1e-3f && doc["series"][2]["unit"].as<std::string>()=="\xC2\xB0" "F");
        gCfg.unitSystem=0;
        for(int i=0;i<SERIES_MAX;i++) d[i]=SeriesDef();
    }
}
