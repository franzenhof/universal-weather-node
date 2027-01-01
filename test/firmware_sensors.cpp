#include "heltec_board.h"
#include "sensors.h"
#include "board_sensors.h"
#include "globals.h"
#include "DallasTemperature.h"
#include "wind_window.h"
#include "pulse_counter.h"
extern uint32_t hostCounts[PULSE_COUNTER_COUNT];
#include <cassert>
#include <climits>
#include <cmath>

#include "host_air.h"
#include "air_chips.h"
#include "i2c_extra.h"
#include "config.h"
#include "sources.h"
#include "series_def.h"
#include "station_table.h"
#include <cstring>
const char* seriesAinUnit(int ch);
static bool near(float a,float b,float e=0.01f){ return std::fabs(a-b)<=e; }
static void airOff(){ for(int c=0;c<AIR_CHIP_COUNT;c++){ hostAirOn[c]=false; hostAirFail[c]=false; } hostAirSda=-1;
    hostAirAddr[AIR_SHT4X]=0x44; hostAirAddr[AIR_BME280]=0x76; hostAirAddr[AIR_BMP390]=0x77; hostAirAddr[AIR_BMP280]=0x77;
    hostAirAddr[AIR_VEML7700]=0x10; hostAirAddr[AIR_BH1750]=0x23; hostAirAddr[AIR_SHT3X]=0x45; hostAirAddr[AIR_AHT20]=0x38;
    hostAirAddr[AIR_BMP581]=0x47; hostAirAddr[AIR_MLX90614]=0x5A; hostAirAddr[AIR_SCD41]=0x62; hostAirAddr[AIR_ADS1115]=0x48; hostAirAddr[AIR_INA219]=0x40;
    hostAirAddr[AIR_INA226]=0x41; hostAirAddr[AIR_HTU21]=0x40; hostAhtTriggered=false; hostHtuPending=0; hostAdsConf=0x8583; }
static AirMask airFound(){ AirMask m=0; uint8_t a; for(int c=0;c<AIR_CHIP_COUNT;c++) if(sensorsAirChip((AirChip)c,a)) m|=airBit((AirChip)c); return m; }

int main()
{
    gCfg.pcbVersion=20; gBoard.pcb=true;   // PCB v2.0 (revision ID read)
    sensorsInit(getPins());
    hostProbeCount=3;
    assert(!oneWireMeasured());   // before the first cycle: "not measured yet", not "not found"
    startOneWireConversion();
    assert(!oneWireMeasured());
    assert(digitalRead(boardPins().oneWireSw)==HIGH);
    // read after the conversion time (board_sensors.h bsDsReadable), not on the bus's "done"
    hostNow+=BS_DS_CONVERSION_MS-1;
    assert(!pollOneWireConversion());
    hostNow++;
    assert(pollOneWireConversion() && oneWireMeasured());
    assert(digitalRead(boardPins().oneWireSw)==LOW);
    assert(bus1Temps[0]==10.5f && bus1Temps[2]==14.5f);

    // a probe that reports "done" at once (copies): still not read before the conversion time
    hostConversionComplete=true;
    startOneWireConversion();
    assert(!pollOneWireConversion());
    hostNow+=BS_DS_CONVERSION_MS;
    assert(pollOneWireConversion());
    assert(bus1Temps[0]==10.5f && bus1Temps[2]==14.5f);
    assert(digitalRead(boardPins().oneWireSw)==LOW);
    // a bad CRC on the first reads: read again, the slot keeps its value (the legacy ds18b20 array stays in step with the pool)
    hostProbeFailReads=2;
    startOneWireConversion();
    hostNow+=BS_DS_CONVERSION_MS;
    assert(pollOneWireConversion() && bus1Temps[0]==10.5f && hostProbeFailReads==0);
    hostProbeFailReads=100;   // a probe that never reads: empty for this cycle, no loop
    startOneWireConversion();
    hostNow+=BS_DS_CONVERSION_MS;
    assert(pollOneWireConversion() && bus1Temps[0]==DEVICE_DISCONNECTED_C);
    hostProbeFailReads=0;
    startOneWireConversion();
    hostNow+=BS_DS_CONVERSION_MS;
    assert(pollOneWireConversion() && bus1Temps[0]==10.5f);

    hostProbeCount=1;hostConversionComplete=false;
    startOneWireConversion();
    assert(bus1Temps[0]==10.5f && bus1Temps[2]==DEVICE_DISCONNECTED_C);   // a probe that left: its slot is empty at once

    hostProbeCount=0;
    startOneWireConversion();
    assert(pollOneWireConversion() && bus1Count==0);
    assert(digitalRead(boardPins().oneWireSw)==LOW);

    hostProbeCount=1;
    hostNow=ULONG_MAX-500;   // millis() wraps during the conversion
    startOneWireConversion();
    hostNow+=BS_DS_CONVERSION_MS-1;
    assert(!pollOneWireConversion());
    hostNow++;
    assert(pollOneWireConversion() && bus1Temps[0]==10.5f);
    gBoard.pcb=false; gCfg.pcbVersion=0;      // no PCB: DS18B20 on GPIO43, supply not switched
    sensorsInit(getPins());
    hostConversionComplete=true;
    startOneWireConversion();
    hostNow+=BS_DS_CONVERSION_MS;
    assert(bus1Count==1 && pollOneWireConversion() && bus1Temps[0]==10.5f);
    hostProbeCount=0;                         // nothing wired
    startOneWireConversion();
    assert(bus1Count==0 && pollOneWireConversion());
    hostProbeCount=1;
    gBoard.pcb=true; gCfg.pcbVersion=20;
    sensorsInit(getPins());

    // ---- settling after the start: wind and rain pulses ignored for PULSE_SETTLE_MS ----
    gCfg.windEn=1;gCfg.rainEn=1;
    assert(pulseSettling());                  // before the end of setup()
    pulseSettleStart();
    hostCounts[PCNT_UNIT_WINDSPEED]=0;hostCounts[PCNT_UNIT_RAIN]=0;readPulseCounters();
    hostCounts[PCNT_UNIT_WINDSPEED]=63;hostCounts[PCNT_UNIT_RAIN]=5;hostNow+=1000;   // the burst: 63 pulses in 1 s = 226 km/h
    {
        const float before=rainSinceStartMm();
        PulseSample s0=readPulseCounters();
        assert(!s0.windValid && s0.rainMm==0.0f && rainSinceStartMm()==before);
    }
    hostNow+=PULSE_SETTLE_MS;
    assert(!pulseSettling());
    sensorsInit(getPins());                   // counters back to 0 for the wrap tests below

    // ---- PCNT: accumulated counts across hardware overflows ----
    gCfg.windMsPerPps=0.001f;   // high-pulse anemometer
    hostCounts[PCNT_UNIT_WINDSPEED]=0;readPulseCounters();
    hostCounts[PCNT_UNIT_WINDSPEED]=2u*32767u+100u;hostNow+=60000;
    PulseSample ps=readPulseCounters();
    assert(ps.windValid && ps.windPulses==2u*32767u+100u);   // > 65535: no uint16 truncation
    // 32-bit count wrapping around between two reads
    hostCounts[PCNT_UNIT_WINDSPEED]=0xFFFFFFF0u;readPulseCounters();
    hostCounts[PCNT_UNIT_WINDSPEED]=20u;hostNow+=1000;
    ps=readPulseCounters();assert(ps.windPulses==36u);
    gCfg.windMsPerPps=1.00584f;
    // hardware wrapped, but the driver's overflow interrupt has not run yet
    // (count reads 32767 too low): counted once, not twice
    assert(pulseCounterMonotonic(32767u+10u, 32767u+5u)==32767u+10u);
    assert(pulseCounterMonotonic(50u, 32767u+5u)==32767u+50u);     // pending overflow added
    assert(pulseCounterMonotonic(32767u+60u, 32767u+50u)==32767u+60u);   // interrupt ran: exact again
    assert(pulseCounterMonotonic(3u, 0xFFFFFFF0u)==3u);           // 32-bit wrap is not a pending overflow

    // ---- air sensors: pure parts (air_chips.h) ----
    {
        const uint8_t beef[2]={0xBE,0xEF}; assert(sht4xCrc(beef)==0x92);          // Sensirion's datasheet example
        uint8_t f[6]={0x66,0x66,0,0x80,0x00,0}; f[2]=sht4xCrc(f); f[5]=sht4xCrc(f+3);
        float t,h; assert(sht4xDecode(f,t,h) && near(t,25.0f,0.01f) && near(h,56.5f,0.01f));
        f[5]^=1; assert(!sht4xDecode(f,t,h));                                       // CRC error
        uint8_t z[6]={0xFF,0xFF,0,0x00,0x00,0}; z[2]=sht4xCrc(z); z[5]=sht4xCrc(z+3);
        assert(sht4xDecode(z,t,h) && near(t,130.0f) && h==0.0f);                     // RH clipped at 0
        assert(boschIdentify(0x00,0x60)==AIR_BME280 && boschIdentify(0x00,0x58)==AIR_BMP280);
        assert(boschIdentify(0x60,0x00)==AIR_BMP390 && boschIdentify(0x50,0xFF)==AIR_BMP390);   // BMP388 too
        assert(boschIdentify(0x60,0x60)==AIR_CHIP_COUNT && boschIdentify(-1,0x12)==AIR_CHIP_COUNT);
        const uint8_t all=airBit(AIR_SHT4X)|airBit(AIR_BME280)|airBit(AIR_BMP390)|airBit(AIR_BMP280);
        assert(airThChip(all)==AIR_SHT4X && airPressChip(all)==AIR_BMP390);
        assert(airThChip(airBit(AIR_BME280)|airBit(AIR_BMP280))==AIR_BME280 && airPressChip(airBit(AIR_BME280)|airBit(AIR_BMP280))==AIR_BME280);
        assert(airThChip(airBit(AIR_BMP280))==-1 && airPressChip(airBit(AIR_SHT4X))==-1);
    }

    // ---- air sensors on the bus: every combination of the four chips ----
    airOff();
    for(int m=0;m<16;m++){
        if((m&airBit(AIR_BMP390)) && (m&airBit(AIR_BMP280))) continue;   // both default to 0x77
        airOff();
        for(int c=0;c<4;c++){ hostAirOn[c]=(m>>c)&1; hostAirT[c]=10.0f+c; hostAirH[c]=40.0f+c; hostAirP[c]=95000.0f+100.0f*c; }
        if((m&airBit(AIR_BME280)) && (m&airBit(AIR_BMP280)) ) hostAirAddr[AIR_BMP280]=0x77;
        sensorsInit(getPins());
        assert(airFound()==m);
        assert(boardThPresent==((m&AIR_TH_CHIPS)!=0) && boardPressPresent==((m&AIR_PRESS_CHIPS)!=0));
        boardTempC=boardHumidity=boardPressAbs=-1.0f;
        const AirRead r=readBoardAir();
        const int th=airThChip((uint8_t)m), pc=airPressChip((uint8_t)m);
        assert(r.th==(th>=0) && r.press==(pc>=0));
        if(th>=0) assert(near(boardTempC,10.0f+th) && near(boardHumidity,40.0f+th));
        else      assert(boardTempC==-1.0f);
        if(pc>=0) assert(near(boardPressAbs,950.0f+pc));
    }

    // ---- fallback, implausible readings, hot-plug ----
    airOff();
    hostAirOn[AIR_SHT4X]=hostAirOn[AIR_BME280]=hostAirOn[AIR_BMP390]=true;
    hostAirT[AIR_SHT4X]=21.5f; hostAirH[AIR_SHT4X]=55.0f;
    hostAirT[AIR_BME280]=23.0f; hostAirH[AIR_BME280]=50.0f; hostAirP[AIR_BME280]=95100.0f;
    hostAirP[AIR_BMP390]=95000.0f;
    sensorsInit(getPins());
    {
        AirRead r=readBoardAir();
        assert(r.th && r.press && near(boardTempC,21.5f) && near(boardHumidity,55.0f) && near(boardPressAbs,950.0f));
        hostAirFail[AIR_SHT4X]=true;                     // SHT4x fails: the BME280 takes over at once
        r=readBoardAir();
        assert(r.th && near(boardTempC,23.0f) && boardThPresent && !(airFound()&airBit(AIR_SHT4X)));
        hostAirFail[AIR_SHT4X]=false;                    // and gives it back at the next sample
        r=readBoardAir(); assert(near(boardTempC,21.5f) && (airFound()&airBit(AIR_SHT4X)));
        hostAirP[AIR_BMP390]=20000.0f;                   // implausible: the BME280's pressure, BMP390 re-probed later
        r=readBoardAir(); assert(r.press && near(boardPressAbs,951.0f) && !(airFound()&airBit(AIR_BMP390)));
        hostAirP[AIR_BMP390]=95000.0f;
        r=readBoardAir(); assert(near(boardPressAbs,950.0f));
        hostAirH[AIR_BME280]=150.0f; hostAirOn[AIR_SHT4X]=false;   // SHT4x unplugged, BME280 implausible
        r=readBoardAir(); assert(!r.th && r.press && !boardThPresent && boardPressPresent && near(boardHumidity,55.0f));
        hostAirH[AIR_BME280]=50.0f;
        r=readBoardAir(); assert(r.th && near(boardTempC,23.0f) && boardThPresent);   // re-probed
        hostAirOn[AIR_SHT4X]=true;                       // plugged in again (hot-plug): found at the next periodic search (5 min)
        r=readBoardAir(); assert(near(boardTempC,23.0f));
        hostNow+=300001;
        r=readBoardAir(); assert(near(boardTempC,21.5f));
    }
    // ---- light sensors: pure parts ----
    {
        assert(airLightChip(airBit(AIR_VEML7700)|airBit(AIR_BH1750))==AIR_VEML7700 && airLightChip(airBit(AIR_BH1750))==AIR_BH1750);
        assert(airLightChip(airBit(AIR_SHT4X)|airBit(AIR_BME280))==-1);
        assert(vemlConf(0)==0x1300 && vemlConf(1)==0x1000 && vemlConf(2)==0x0800);   // x1/8 25 ms, x1/8 100 ms, x2 100 ms
        // Vishay's example: 1500 lx uncorrected (x1/4, 100 ms) is 1658 lx; the same light at x1/8, 100 ms
        assert(near(vemlLux((uint16_t)lround(1500/0.5376),1),1658.0f,2.0f));
        assert(near(vemlLux(1000,2),33.6f));                                       // x2: linear
        assert(vemlNextStep(2000,0)==1 && vemlNextStep(100,1)==1 && vemlNextStep(50,1)==2);   // 5.3 klx -> 100 ms; 54 lx stays; 27 lx -> x2
        assert(vemlNextStep(3000,2)==1 && vemlNextStep(1000,2)==2);                 // 101 lx leaves x2, 34 lx stays
        assert(vemlNextStep(65535,1)==0 && vemlSaturated(65535,1) && !vemlSaturated(65535,0));
        assert(near(bh1750Lux(65535,BH1750_MT_SUN),121557.0f,5.0f) && near(bh1750Lux(1000,69),833.33f));
        assert(bh1750NextMt(100,BH1750_MT_SUN)==BH1750_MT_DUSK && bh1750NextMt(10000,BH1750_MT_SUN)==BH1750_MT_SUN);
        assert(bh1750NextMt(65535,BH1750_MT_DUSK)==BH1750_MT_SUN && bh1750Saturated(65535,BH1750_MT_DUSK));
    }
    // ---- light sensors on the bus: alone, together, ranging, saturation, hot-plug ----
    {
        airOff(); hostAirOn[AIR_BH1750]=true; hostAirAddr[AIR_BH1750]=0x5C; hostAirLux[AIR_BH1750]=80000.0f;
        sensorsInit(getPins());
        uint8_t a; assert(airFound()==airBit(AIR_BH1750) && sensorsAirChip(AIR_BH1750,a) && a==0x5C && boardLightPresent);
        assert(!boardThPresent && !boardPressPresent && hostBh1750Mt==BH1750_MT_SUN);
        AirRead r=readBoardAir(); assert(r.light && !r.th && near(boardLux,80000.0f,2.0f));     // full sun at MTreg 31
        hostAirLux[AIR_BH1750]=120.0f;
        r=readBoardAir(); assert(r.light && near(boardLux,120.0f,1.0f) && hostBh1750Mt==BH1750_MT_DUSK);   // dusk: longer time
        r=readBoardAir(); assert(near(boardLux,120.0f,0.2f));                                   // finer steps now
        hostAirLux[AIR_BH1750]=50000.0f;                                                         // sun again: saturated
        r=readBoardAir(); assert(!r.light && boardLightPresent && hostBh1750Mt==BH1750_MT_SUN);   // dropped, back to MTreg 31
        r=readBoardAir(); assert(r.light && near(boardLux,50000.0f,2.0f));

        airOff(); hostAirOn[AIR_VEML7700]=true; hostAirOn[AIR_BH1750]=true; hostAirOn[AIR_BME280]=true;
        hostAirLux[AIR_VEML7700]=30000.0f; hostAirLux[AIR_BH1750]=29000.0f;
        sensorsInit(getPins());
        assert(airFound()==(airBit(AIR_VEML7700)|airBit(AIR_BH1750)|airBit(AIR_BME280)) && hostVemlConf==vemlConf(0));
        r=readBoardAir(); assert(r.light && r.th && r.press && near(boardLux,30000.0f,30.0f));   // the VEML7700
        hostAirLux[AIR_VEML7700]=10.0f;
        r=readBoardAir(); assert(hostVemlConf==vemlConf(2) || hostVemlConf==vemlConf(1));
        r=readBoardAir(); r=readBoardAir(); assert(hostVemlConf==vemlConf(2) && near(boardLux,10.0f,0.1f));   // dusk: x2
        hostAirLux[AIR_VEML7700]=30000.0f;                // sun: saturated at x2 - the BH1750 stands in for this sample
        r=readBoardAir(); assert(r.light && near(boardLux,29000.0f,2.0f) && hostVemlConf==vemlConf(0));
        r=readBoardAir(); assert(near(boardLux,30000.0f,30.0f));
        hostAirFail[AIR_VEML7700]=true;                   // fails: the BH1750 at once, the VEML7700 re-probed later
        r=readBoardAir(); assert(r.light && near(boardLux,29000.0f,2.0f) && !(airFound()&airBit(AIR_VEML7700)));
        hostAirFail[AIR_VEML7700]=false;
        r=readBoardAir(); assert(airFound()&airBit(AIR_VEML7700));
        hostAirOn[AIR_VEML7700]=hostAirOn[AIR_BH1750]=false;   // both unplugged
        r=readBoardAir(); assert(!r.light && !boardLightPresent && r.th);
        hostAirOn[AIR_VEML7700]=true;                      // hot-plug
        r=readBoardAir(); assert(boardLightPresent && (airFound()&airBit(AIR_VEML7700)));
        airOff();
    }
    // ---- further I2C chips: pure parts, with the datasheets' own examples ----
    {
        float t,h,c,co2;
        uint8_t s3[6]; s3[0]=0x66; s3[1]=0x66; s3[2]=sensirionCrc(s3); s3[3]=0x80; s3[4]=0x00; s3[5]=sensirionCrc(s3+3);
        assert(sht3xDecode(s3,t,h) && near(t,25.0f) && near(h,50.0f,0.01f));
        s3[2]^=1; assert(!sht3xDecode(s3,t,h));
        // Melexis: read word SA 0x5A, RAM 0x07 -> 0x3AD2, PEC 0x30
        assert(mlxPec(0x5A,0x07,0xD2,0x3A)==0x30 && mlxTemp(0x3AD2,c) && near(c,28.01f) && !mlxTemp(0x8000,c));
        // Sensirion SCD4x: 0x01f4 0x33 0x6667 0xa2 0x5eb9 0x3c = 500 ppm, 25 °C, 37 %
        const uint8_t scd[9]={0x01,0xf4,0x33,0x66,0x67,0xa2,0x5e,0xb9,0x3c};
        assert(scd41Decode(scd,co2,t,h) && co2==500.0f && near(t,25.0f) && near(h,37.0f,0.01f));
        uint8_t bad[9]; memcpy(bad,scd,9); bad[8]^=1; assert(!scd41Decode(bad,co2,t,h));
        const uint8_t ready[3]={0x80,0x00,0xa2}; uint16_t w; assert(scd41Words(ready,1,&w) && w==0x8000);   // "not ready" example
        // TI: INA219 shunt 07D0h = 20 mV, bus 5D98h = 11.98 V; INA226 shunt 1F40h = 20 mV, bus 2570h = 11.98 V
        assert(near(ina219ShuntV(0x07D0),0.020f,1e-6f) && near(ina219BusV(0x5D98),11.98f,0.001f));
        assert(near(ina226ShuntV(0x1F40),0.020f,1e-6f) && near(ina226BusV(0x2570),11.98f,0.001f));
        assert(adsConfig(0)==0xC383 && adsConfig(3)==0xF383 && near(adsVolts(8000),1.0f,0.001f));   // AIN0 / AIN3 vs GND, +-4.096 V
        // AHT20: a frame built by hand (45 %, 21.5 °C)
        uint8_t a7[7]={0x18,0,0,0,0,0,0};
        const uint32_t ah=(uint32_t)lround(0.45*1048576), at=(uint32_t)lround((21.5+50)/200*1048576);
        a7[1]=(uint8_t)(ah>>12); a7[2]=(uint8_t)(ah>>4); a7[3]=(uint8_t)((ah&15)<<4|(at>>16&15)); a7[4]=(uint8_t)(at>>8); a7[5]=(uint8_t)at; a7[6]=aht20Crc(a7,6);
        assert(aht20Decode(a7,t,h) && near(t,21.5f) && near(h,45.0f));
        a7[0]|=0x80; assert(!aht20Decode(a7,t,h));                                        // busy
        assert(cloudCoverPct(10,-20)==0.0f && cloudCoverPct(10,7)==100.0f && near(cloudCoverPct(10,-5),50.0f));
        AinDef d; char f[80];
        assert(ainParse("",d) && !d.on());
        assert(ainParse("Pegel|cm|0.6|3|0|200",d) && d.on() && !strcmp(d.unit,"cm") && near(d.value(1.8f),100.0f));
        ainFormat(d,f,sizeof(f)); assert(!strcmp(f,"Pegel|cm|0.6|3|0|200"));
        assert(!ainParse("a|b|1|2|3",d) && !ainParse("a|b|1|x|3|4",d));
        char cl[12]; ainClean(" a|b\x01" "c ",cl,sizeof(cl)); assert(!strcmp(cl,"abc"));
        assert(airThChip(airBit(AIR_SHT3X)|airBit(AIR_BME280)|airBit(AIR_AHT20))==AIR_SHT3X && airThChip(airBit(AIR_AHT20))==AIR_AHT20);
        assert(airThChip(airBit(AIR_SHT4X)|airBit(AIR_SHT3X))==AIR_SHT4X && airPowerChip(airBit(AIR_INA219)|airBit(AIR_INA226))==AIR_INA226);
    }
    // ---- further I2C chips on the bus, all at once ----
    {
        airOff();
        for (AirChip c : {AIR_SHT3X, AIR_AHT20, AIR_BMP280, AIR_MLX90614, AIR_SCD41, AIR_ADS1115, AIR_INA226, AIR_INA219}) hostAirOn[c]=true;
        hostAirT[AIR_SHT3X]=18.0f; hostAirH[AIR_SHT3X]=60.0f; hostAirT[AIR_AHT20]=19.0f; hostAirH[AIR_AHT20]=62.0f;
        hostAirT[AIR_MLX90614]=15.0f; hostAirX[AIR_MLX90614]=-12.0f;
        hostAirX[AIR_SCD41]=640.0f; hostAirT[AIR_SCD41]=24.0f; hostAirH[AIR_SCD41]=40.0f;
        hostAirX[AIR_INA226]=12.6f; hostAirAmps[AIR_INA226]=0.5f; hostAirX[AIR_INA219]=5.0f; hostAirAmps[AIR_INA219]=0.2f;
        hostAinV[0]=1.8f; hostAinV[2]=2.0f;
        strcpy(gCfg.ain[0],"Pegel|cm|0.6|3|0|200"); gCfg.ain[2][0]='\0'; gCfg.inaShuntMohm=100;
        stTestSnap().tempValid=false;
        sensorsInit(getPins());
        const AirMask want=airBit(AIR_SHT3X)|airBit(AIR_AHT20)|airBit(AIR_BMP280)|airBit(AIR_MLX90614)|airBit(AIR_SCD41)|airBit(AIR_ADS1115)|airBit(AIR_INA226)|airBit(AIR_INA219);
        assert(airFound()==want && boardThPresent && boardPressPresent);
        uint8_t a; assert(sensorsAirChip(AIR_SHT3X,a) && a==0x45 && sensorsAirChip(AIR_INA226,a) && a==0x41);
        AirRead r=readBoardAir();
        assert(r.th && near(boardTempC,18.0f,0.01f) && near(boardHumidity,60.0f,0.01f));      // SHT3x before the AHT20
        assert(gI2c.skyOk && near(gI2c.skyC,-12.0f,0.02f) && near(gI2c.skyAmbC,15.0f,0.02f) && gI2c.cloudPct==0.0f);   // 27 K: clear (its own temperature as the air)   // 27 K: own temperature as the air
        assert(gI2c.co2Ok && gI2c.co2Ppm==640.0f && near(gI2c.co2TempC,24.0f,0.01f));
        assert(gI2c.powerOk && near(gI2c.busV,12.6f,0.002f) && near(gI2c.currentA,0.5f,0.001f) && near(gI2c.powerW,6.3f,0.02f));   // the INA226
        assert(gI2c.ainOk[0] && near(gI2c.ainV[0],1.8f,0.001f) && near(gI2c.ain[0],100.0f,0.02f) && !gI2c.ainOk[1] && !gI2c.ainOk[2]);
        assert(!strcmp(seriesAinUnit(0),"cm") && !strcmp(seriesFieldUnit(SF_AIN1),"cm") && !strcmp(seriesFieldUnit(SF_VBUS),"V"));
        stTestSnap().tempValid=true; stTestSnap().tempC=3.0f;                    // the selected air temperature: 15 K -> half covered
        r=readBoardAir(); assert(near(gI2c.cloudPct,50.0f,0.2f));
        hostAirOn[AIR_SHT3X]=false;                              // the AHT20 takes over
        r=readBoardAir(); assert(r.th && near(boardTempC,19.0f,0.01f) && near(boardHumidity,62.0f,0.01f));
        hostAirFail[AIR_INA226]=true;                            // the INA219 stands in
        r=readBoardAir(); assert(gI2c.powerOk && near(gI2c.busV,5.0f,0.005f) && near(gI2c.currentA,0.2f,0.001f));
        hostAirFail[AIR_SCD41]=true;                             // no new CO2 value yet: the last one stays
        r=readBoardAir(); assert(gI2c.co2Ok && gI2c.co2Ppm==640.0f);
        hostAirOn[AIR_MLX90614]=hostAirOn[AIR_SCD41]=hostAirOn[AIR_ADS1115]=hostAirOn[AIR_INA219]=hostAirOn[AIR_INA226]=false;
        r=readBoardAir(); assert(!gI2c.skyOk && !gI2c.co2Ok && !gI2c.powerOk && !gI2c.ainOk[0]);
        gCfg.ain[0][0]='\0'; stTestSnap().tempValid=false;
        airOff();
    }
    // ---- GY-21 (HTU21D / SHT21 / Si7021) at 0x40, an INA beside it at 0x41 ----
    {
        float v;
        uint8_t t3[3]={0x66,0x64,0}; t3[2]=htuCrc(t3,2);                 // 0x6664: 23.5 °C, status bit 1 = 0
        assert(htuDecode(t3,false,v) && near(v,-46.85f+175.72f*0x6664/65536.0f) && !htuDecode(t3,true,v));
        uint8_t h3[3]={0x80,0x02,0}; h3[2]=htuCrc(h3,2);                 // humidity frame
        assert(htuDecode(h3,true,v) && near(v,56.5f,0.01f) && !htuDecode(h3,false,v));
        h3[2]^=1; assert(!htuDecode(h3,true,v));
        airOff(); hostAirOn[AIR_HTU21]=true; hostAirT[AIR_HTU21]=21.0f; hostAirH[AIR_HTU21]=48.0f;
        hostAirOn[AIR_INA219]=true; hostAirAddr[AIR_INA219]=0x41; hostAirX[AIR_INA219]=12.0f; hostAirAmps[AIR_INA219]=1.0f;
        hostAirOn[AIR_BME280]=true; hostAirT[AIR_BME280]=25.0f; hostAirH[AIR_BME280]=40.0f;
        sensorsInit(getPins());
        uint8_t a;
        assert(airFound()==(airBit(AIR_HTU21)|airBit(AIR_INA219)|airBit(AIR_BME280)) && sensorsAirChip(AIR_INA219,a) && a==0x41);
        AirRead r=readBoardAir();                                        // humidity arrives now: both known
        assert(r.th && near(boardTempC,21.0f,0.01f) && near(boardHumidity,48.0f,0.01f));   // before the BME280
        assert(gI2c.powerOk && near(gI2c.busV,12.0f,0.005f) && near(gI2c.currentA,1.0f,0.001f));
        hostAirT[AIR_HTU21]=22.0f;
        r=readBoardAir(); assert(near(boardTempC,22.0f,0.01f));         // temperature and humidity in turn
        hostAirOn[AIR_HTU21]=false;                                      // unplugged: no answer, the next trigger fails - the BME280 at once
        r=readBoardAir(); assert(!(airFound()&airBit(AIR_HTU21)) && r.th && near(boardTempC,25.0f,0.01f));
        hostAirOn[AIR_HTU21]=true;                                       // back: found again (temperature at the probe, humidity next)
        r=readBoardAir(); assert(airFound()&airBit(AIR_HTU21));
        r=readBoardAir(); assert(r.th && near(boardTempC,22.0f,0.01f) && near(boardHumidity,48.0f,0.01f));
        // an INA219 at 0x40 alone: its answer to the HTU21D probe has no valid CRC - found as the INA
        airOff(); hostAirOn[AIR_INA219]=true; hostAirX[AIR_INA219]=5.0f;
        sensorsInit(getPins());
        assert(airFound()==airBit(AIR_INA219) && sensorsAirChip(AIR_INA219,a) && a==0x40);
        airOff();
    }
    // an SHT3x at 0x44 (no SHT4x): found as an SHT3x, the SHT4x probe does not take it
    {
        airOff(); hostAirOn[AIR_SHT3X]=true; hostAirAddr[AIR_SHT3X]=0x44; hostAirT[AIR_SHT3X]=12.0f;
        sensorsInit(getPins());
        uint8_t a; assert(airFound()==airBit(AIR_SHT3X) && sensorsAirChip(AIR_SHT3X,a) && a==0x44);
        assert(readBoardAir().th && near(boardTempC,12.0f,0.01f));
        airOff();
    }
    // BMP280 without a plausible pressure: the log line names raw values and calibration (GitHub #17)
    {
        char line[200];
        const uint8_t reset[10] = { 0x00, 0x27, 0x00, 0x80, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00 };
        bmp280Diag(line, sizeof(line), 0.0f, reset, 0, 0);
        assert(strstr(line, "raw pressure 0x80000 (no measurement)") && strstr(line, "raw temperature 0x80000 (no measurement)") &&
               strstr(line, "ctrl 0x27") && strstr(line, "(calibration not read)"));
        const uint8_t meas[10] = { 0x00, 0x2D, 0x00, 0x65, 0x5A, 0xC0, 0x7E, 0xED, 0x00, 0x00 };   // datasheet example values
        bmp280Diag(line, sizeof(line), 2500.0f, meas, 27504, 36477);
        assert(strstr(line, "read 2500.0 hPa") && strstr(line, "raw pressure 0x655AC,") && strstr(line, "raw temperature 0x7EED0,") &&
               strstr(line, "T1 27504 P1 36477") && !strstr(line, "not read") && !strstr(line, "no measurement"));
    }
    // I2C test verdict (TODO 93): the bus, and a Bosch chip over three readings
    {
        assert(strstr(i2cBusVerdict(0, 1, 2), "held low") && strstr(i2cBusVerdict(1, 1, 0), "no chip answers") && strstr(i2cBusVerdict(1, 1, 1), "works"));
        const uint8_t dead[3][10] = { { 0, 0x27, 0, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xC0, 0 }, { 0, 0x27, 0, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xC0, 0 },
                                      { 0, 0x27, 0, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xC0, 0 } };   // GitHub #17: 0x00000 / 0xFFFFC every time
        assert(strstr(boschVerdict(dead, 3, 0, 27504, 36477), "probably faulty"));
        const uint8_t rst[3][10] = { { 0, 0x27, 0, 0x80, 0, 0, 0x80, 0, 0, 0 }, { 0, 0x27, 0, 0x80, 0, 0, 0x80, 0, 0, 0 }, { 0, 0x27, 0, 0x80, 0, 0, 0x80, 0, 0, 0 } };
        assert(strstr(boschVerdict(rst, 3, 0, 27504, 36477), "never measured"));
        assert(strstr(boschVerdict(rst, 3, 0, 0xFFFF, 36477), "calibration"));
        uint8_t good[3][10] = { { 0, 0x2D, 0, 0x65, 0x5A, 0xC0, 0x7E, 0xED, 0, 0 }, { 0, 0x2D, 0, 0x65, 0x5B, 0x10, 0x7E, 0xEE, 0, 0 }, { 0, 0x2D, 0, 0x65, 0x5A, 0x80, 0x7E, 0xED, 0x40, 0 } };
        assert(boschVerdict(good, 3, 3, 27504, 36477) == nullptr);
        assert(strstr(boschVerdict(good, 3, 2, 27504, 36477), "loose contact"));
        const uint8_t frozen[3][10] = { { 0, 0x2D, 0, 0x65, 0x5A, 0xC0, 0x7E, 0xED, 0, 0 }, { 0, 0x2D, 0, 0x65, 0x5A, 0xC0, 0x7E, 0xED, 0, 0 }, { 0, 0x2D, 0, 0x65, 0x5A, 0xC0, 0x7E, 0xED, 0, 0 } };
        assert(strstr(boschVerdict(frozen, 3, 0, 27504, 36477), "do not change"));
    }
    // I2C test report: what the Bosch ID registers mean
    assert(!strcmp(boschRegDName(0x58), "BMP280") && !strcmp(boschRegDName(0x60), "BME280") && !strcmp(boschRegDName(-1), "no answer") &&
           !strcmp(boschRegDName(0x12), "not a Bosch ID") && !strcmp(boschReg00Name(0x60), "BMP390") && !strcmp(boschReg00Name(0x50), "BMP388"));
    // BMP581 / BMP585 (0x47): found by its ID, preferred over the BMP390, decoded (air_chips.h)
    {
        uint8_t b[6] = { 0x00, 0x80, 0x15, 0x40, 0x0B, 0x5D };   // 21.5 °C (0x158000 / 65536), 0x5D0B40 / 64 Pa
        float t, p;
        bmp581Decode(b, t, p);
        assert(near(t, 21.5f) && near(p, ((0x5D0B40) / 64.0f) / 100.0f));
        const uint8_t neg[6] = { 0x00, 0x00, 0xF6, 0, 0, 0 };    // -10 °C (two's complement)
        bmp581Decode(neg, t, p);
        assert(near(t, -10.0f));
        assert(bmp581IdOk(0x50) && bmp581IdOk(0x51) && !bmp581IdOk(0x60));
        assert(bmp581NvmOk(0x02) && !bmp581NvmOk(0x06) && !bmp581NvmOk(0x00) && !bmp581NvmOk(-1));
        assert(airPressChip(airBit(AIR_BMP581) | airBit(AIR_BMP390) | airBit(AIR_BME280)) == AIR_BMP581);
    }
    {
        airOff(); hostAirOn[AIR_BMP581]=true; hostAirP[AIR_BMP581]=96012.0f; hostAirT[AIR_BMP581]=19.0f;
        hostAirOn[AIR_BMP390]=true; hostAirP[AIR_BMP390]=95000.0f;
        sensorsInit(getPins());
        AirRead r=readBoardAir();
        assert(airFound()==(airBit(AIR_BMP581)|airBit(AIR_BMP390)) && boardPressPresent && r.press && near(boardPressAbs,960.12f));
        { uint8_t a; assert(sensorsAirChip(AIR_BMP581,a) && a==0x47); }
        hostAirFail[AIR_BMP581]=true;                             // a failed read: the BMP390 takes over, the BMP581 is re-probed later
        r=readBoardAir(); assert(r.press && near(boardPressAbs,950.0f) && !(airFound()&airBit(AIR_BMP581)));
        hostAirFail[AIR_BMP581]=false;
        r=readBoardAir(); assert(r.press && near(boardPressAbs,960.12f) && (airFound()&airBit(AIR_BMP581)));   // back
        airOff();
    }

    // a BMP390 on 0x76 and a BMP280 on 0x77: each found by its own ID register
    airOff(); hostAirOn[AIR_BMP390]=true; hostAirAddr[AIR_BMP390]=0x76; hostAirOn[AIR_BMP280]=true;
    sensorsInit(getPins());
    assert(airFound()==(airBit(AIR_BMP390)|airBit(AIR_BMP280)) && !boardThPresent && boardPressPresent);
    { uint8_t a; assert(sensorsAirChip(AIR_BMP390,a) && a==0x76 && sensorsAirChip(AIR_BMP280,a) && a==0x77); }
    airOff();

    // ---- air sensor pins (B9): PCB 41/42; wireless 47/48, old wiring 41/42 only while GNSS is off ----
    {
        int sda,scl; bool old; uint8_t addr;
        sensorsInit(getPins());
        sensorsAirBus(sda,scl,old); assert(sda==41 && scl==42 && !old);   // PCB (above)
        const bool pcb=gBoard.pcb; const int pcbVer=gCfg.pcbVersion;
        gBoard.pcb=false; gCfg.pcbVersion=0; gCfg.gnssEn=0;
        hostAirOn[AIR_SHT4X]=true; hostAirSda=41;                         // old wiring, an SHT4x alone
        sensorsInit(getPins()); sensorsAirBus(sda,scl,old);
        assert(boardThPresent && !boardPressPresent && sda==41 && scl==42 && old);
        gCfg.gnssEn=1;                                                    // GNSS on: 41/42 never touched
        sensorsInit(getPins()); sensorsAirBus(sda,scl,old);
        assert(!boardThPresent && sda==47 && scl==48 && !old);
        hostAirSda=47; hostAirOn[AIR_BME280]=true; hostAirAddr[AIR_BME280]=0x77;   // moved to 47/48, a BME280 added
        assert(readBoardAir().th && boardThPresent && boardPressPresent);  // hot-plug on 47/48
        sensorsInit(getPins()); sensorsAirBus(sda,scl,old);
        assert(sda==47 && scl==48 && !old && sensorsAirChip(AIR_BME280,addr) && addr==0x77);
        gCfg.gnssEn=0; airOff(); hostAirSda=47;                           // nothing anywhere: waits on 47/48
        sensorsInit(getPins()); sensorsAirBus(sda,scl,old);
        assert(!boardThPresent && !boardPressPresent && sda==47 && scl==48 && !old);
        airOff();
        gBoard.pcb=pcb; gCfg.pcbVersion=pcbVer;
        sensorsInit(getPins());
    }

    // ---- rain reset: the per-path windows keep counting ----
    rainSinceStartAdd((5.0f) - rainSinceStartMm());
    RainWindow w;w.reset(rainWindowTotalMm(),0);
    rainSinceStartAdd(0.4f);                  // rain before the reset
    resetRainAccumulator();
    assert(rainSinceStartMm()==0.0f);
    rainSinceStartAdd(0.2f);                  // and after it
    assert(std::fabs(w.amount(rainWindowTotalMm())-0.6f)<0.001f);
}
