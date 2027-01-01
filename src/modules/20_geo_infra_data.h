#ifndef EXOCET_20_GEO_INFRA_DATA_H
#define EXOCET_20_GEO_INFRA_DATA_H

/* ------------------------------------------------------------------------- */
/* Major Global Servers: Hyperscale Cloud Regions, IXPs & Root Clusters      */
/* ------------------------------------------------------------------------- */
typedef struct
{
    const char *name;
    const char *provider;
    const char *city;
    const char *cc;
    double lat;
    double lon;
    int tier; /* 1 = Global Mega-Hub / IXP, 2 = Major Cloud Region */
} GeoMajorServer;

static const GeoMajorServer kGeoMajorServers[] = {
    /* North America */
    {"AWS us-east-1 / Equinix DC", "AWS / Equinix",     "Ashburn, VA",     "US",  39.04,  -77.49, 1},
    {"NYIIX / Google US-East",     "IXP / Google",      "New York",        "US",  40.71,  -74.01, 1},
    {"Equinix SV / Silicon Valley","Equinix / Meta",    "San Jose, CA",    "US",  37.34, -121.89, 1},
    {"AWS us-west-2 / Azure West", "AWS / Azure",       "Seattle / OR",    "US",  45.84, -119.70, 2},
    {"CoreSite LA / One Wilshire", "IXP / Any2",        "Los Angeles",     "US",  34.05, -118.25, 1},
    {"Equinix DA / Azure South",   "Equinix / Azure",   "Dallas, TX",      "US",  32.78,  -96.80, 2},
    {"NAP of the Americas",        "Equinix MI1",       "Miami, FL",       "US",  25.77,  -80.19, 1},
    {"Google Central / Council B.", "Google Cloud",     "Iowa",            "US",  41.26,  -95.86, 2},
    {"TorIX / AWS ca-central",     "IXP / AWS",         "Toronto",         "CA",  43.65,  -79.38, 2},

    /* South America */
    {"IX.br / AWS sa-east-1",      "IX.br / AWS",       "Sao Paulo",       "BR", -23.55,  -46.63, 1},
    {"EllaLink / Fortaleza Hub",   "Subsea Gateway",    "Fortaleza",       "BR",  -3.73,  -38.52, 1},
    {"Equinix ST / Google SCL",    "Google / Equinix",  "Santiago",        "CL", -33.45,  -70.67, 2},
    {"CABASE Buenos Aires",        "IXP",               "Buenos Aires",    "AR", -34.60,  -58.38, 2},

    /* Europe */
    {"DE-CIX / AWS eu-central-1",  "DE-CIX / AWS",      "Frankfurt",       "DE",  50.11,    8.68, 1},
    {"AMS-IX / Azure West EU",     "AMS-IX / Azure",    "Amsterdam",       "NL",  52.37,    4.90, 1},
    {"LINX / Telehouse Docklands", "LINX / Cloudflare", "London",          "GB",  51.51,   -0.01, 1},
    {"AWS eu-west-1 / Google DUB", "AWS / Google",      "Dublin",          "IE",  53.35,   -6.26, 1},
    {"Equinix LS1 / EllaLink EU",  "Equinix / Subsea",  "Lisbon",          "PT",  38.72,   -9.14, 1},
    {"France-IX / Equinix PA",     "France-IX / AWS",   "Paris",           "FR",  48.86,    2.35, 1},
    {"ESPANIX / Azure Spain",      "IXP / Azure",       "Madrid",          "ES",  40.42,   -3.70, 2},
    {"MIX-IT / AWS eu-south-1",    "MIX / AWS",         "Milan",           "IT",  45.46,    9.19, 2},
    {"Netnod / AWS eu-north-1",    "Netnod / AWS",      "Stockholm",       "SE",  59.33,   18.07, 1},
    {"Google Hamina DC",           "Google Cloud",      "Hamina",          "FI",  60.57,   27.20, 2},
    {"MSK-IX / Moscow Backbone",   "IXP",               "Moscow",          "RU",  55.75,   37.62, 2},

    /* Middle East & Africa */
    {"UAE-IX / AWS me-central-1",  "DE-CIX / AWS",      "Dubai",           "AE",  25.20,   55.27, 1},
    {"NAPAfrica / Azure SA",       "Teraco / Azure",    "Johannesburg",    "ZA", -26.20,   28.05, 1},
    {"AWS af-south-1",             "AWS",               "Cape Town",       "ZA", -33.92,   18.42, 2},
    {"IXPN / Equinix LG",          "IXP / Subsea",      "Lagos",           "NG",   6.52,    3.38, 2},
    {"Cairo / Suez Cable Hub",     "Subsea Gateway",    "Cairo",           "EG",  30.04,   31.24, 2},

    /* Asia-Pacific */
    {"SGIX / AWS ap-southeast-1",  "Equinix / AWS",     "Singapore",       "SG",   1.35,  103.82, 1},
    {"BBIX / AWS ap-northeast-1",  "Equinix / AWS",     "Tokyo",           "JP",  35.68,  139.65, 1},
    {"HKIX / Google HK",           "HKIX / Google",     "Hong Kong",       "HK",  22.32,  114.17, 1},
    {"KINX / AWS Seoul",           "IXP / AWS",         "Seoul",           "KR",  37.57,  126.98, 2},
    {"DE-CIX Mumbai / AWS India",  "IXP / AWS",         "Mumbai",          "IN",  19.08,   72.88, 1},
    {"Equinix SY / AWS Sydney",    "Equinix / AWS",     "Sydney",          "AU", -33.87,  151.21, 1},
    {"Alibaba / Tencent Hub",      "Alibaba Cloud",     "Shanghai",        "CN",  31.23,  121.47, 2}
};
#define GEO_MAJOR_SERVER_COUNT ((int)(sizeof(kGeoMajorServers) / sizeof(kGeoMajorServers[0])))

/* ------------------------------------------------------------------------- */
/* Major Submarine Fiber-Optic Backbone Cables                               */
/* ------------------------------------------------------------------------- */
typedef struct
{
    const char *name;
    double lat1, lon1;
    double lat2, lon2;
} GeoSubseaCable;

static const GeoSubseaCable kGeoSubseaCables[] = {
    /* Trans-Atlantic */
    {"MAREA",            36.85,  -75.98,  43.35,   -3.01}, /* Virginia Beach -> Bilbao */
    {"Grace Hopper",     40.71,  -74.01,  50.83,   -4.55}, /* New York -> Bude UK */
    {"Dunant",           36.85,  -75.98,  46.75,   -1.95}, /* Virginia -> France */
    {"TAT-14 / Havfrue", 40.71,  -74.01,  55.47,    8.45}, /* NY -> Denmark */
    {"EllaLink",         38.72,   -9.14,  -3.73,  -38.52}, /* Lisbon -> Fortaleza */

    /* Americas */
    {"Monet / SAm-1",    25.77,  -80.19,  -3.73,  -38.52}, /* Miami -> Fortaleza */
    {"SAm-1 South",      -3.73,  -38.52, -23.55,  -46.63}, /* Fortaleza -> Sao Paulo */
    {"Curie",            34.05, -118.25, -33.05,  -71.62}, /* Los Angeles -> Valparaiso */
    {"US Cross-Country", 37.34, -121.89,  39.04,  -77.49}, /* Silicon Valley -> Ashburn */

    /* Europe - Africa - Middle East - Asia */
    {"2Africa West",     38.72,   -9.14,   6.52,    3.38}, /* Lisbon -> Lagos */
    {"2Africa South",     6.52,    3.38, -33.92,   18.42}, /* Lagos -> Cape Town */
    {"2Africa East",    -33.92,   18.42,  25.20,   55.27}, /* Cape Town -> Dubai */
    {"SEA-ME-WE Med",    43.30,    5.37,  30.04,   31.24}, /* Marseille -> Cairo/Suez */
    {"SEA-ME-WE Red",    30.04,   31.24,  25.20,   55.27}, /* Suez -> Dubai */
    {"SEA-ME-WE Ind",    25.20,   55.27,  19.08,   72.88}, /* Dubai -> Mumbai */
    {"SEA-ME-WE East",   19.08,   72.88,   1.35,  103.82}, /* Mumbai -> Singapore */

    /* Asia-Pacific & Trans-Pacific */
    {"APG",               1.35,  103.82,  22.32,  114.17}, /* Singapore -> Hong Kong */
    {"APG North",        22.32,  114.17,  35.68,  139.65}, /* Hong Kong -> Tokyo */
    {"INDIGO",            1.35,  103.82, -33.87,  151.21}, /* Singapore -> Sydney */
    {"FASTER",           35.68,  139.65,  45.84, -119.70}, /* Tokyo -> Oregon */
    {"JUPITER",          35.68,  139.65,  34.05, -118.25}, /* Tokyo -> Los Angeles */
    {"Southern Cross",  -33.87,  151.21,  34.05, -118.25}  /* Sydney -> Los Angeles */
};
#define GEO_SUBSEA_CABLE_COUNT ((int)(sizeof(kGeoSubseaCables) / sizeof(kGeoSubseaCables[0])))

/* ------------------------------------------------------------------------- */
/* Live Orbiting Satellites (LEO / MEO / GEO)                                */
/* ------------------------------------------------------------------------- */
typedef struct
{
    const char *name;
    const char *orbitType; /* "LEO", "MEO", "GEO" */
    int altKm;
    double altRadiusRatio; /* visual orbit height above 1.0 Earth radius */
    double inclDeg;        /* orbital inclination in degrees */
    double raanDeg;        /* ascending node longitude in degrees */
    double phaseDeg;       /* initial mean anomaly in degrees */
    double speedDegPerSec; /* visual angular speed (deg/s) */
    COLORREF color;
} GeoSatelliteDef;

static const GeoSatelliteDef kGeoSatellites[] = {
    /* Space Station & LEO Broadband */
    {"ISS (Zarya)",       "LEO",   420, 0.085, 51.6,   15.0,   20.0,  7.5, RGB(250, 204, 21)},
    {"Starlink-1042",     "LEO",   550, 0.095, 53.0,   40.0,    0.0,  8.8, RGB(56, 189, 248)},
    {"Starlink-2319",     "LEO",   550, 0.095, 53.0,  130.0,  120.0,  8.8, RGB(56, 189, 248)},
    {"Starlink-3108",     "LEO",   550, 0.095, 53.0,  220.0,  240.0,  8.8, RGB(56, 189, 248)},
    {"Starlink-4891",     "LEO",   550, 0.095, 53.0,  310.0,   75.0,  8.8, RGB(56, 189, 248)},
    {"OneWeb-0412",       "LEO",  1200, 0.125, 87.9,   80.0,  195.0,  6.2, RGB(129, 140, 248)},
    {"Iridium-NEXT 155",  "LEO",   780, 0.105, 86.4,  260.0,  310.0,  6.8, RGB(129, 140, 248)},

    /* MEO Navigation & Relay */
    {"GPS III SV06",      "MEO", 20200, 0.210, 55.0,   60.0,   45.0,  3.2, RGB(52, 211, 153)},
    {"Galileo-28",        "MEO", 23222, 0.225, 56.0,  180.0,  160.0,  2.8, RGB(52, 211, 153)},
    {"O3b mPOWER",        "MEO",  8062, 0.165,  0.5,    0.0,  280.0,  4.4, RGB(45, 212, 191)},

    /* Geostationary Communications Belt (GEO) */
    {"ViaSat-3 Americas", "GEO", 35786, 0.300,  0.0,  -88.9,    0.0,  0.0, RGB(244, 114, 182)},
    {"Intelsat-35e Atl",  "GEO", 35786, 0.300,  0.0,  -34.5,    0.0,  0.0, RGB(244, 114, 182)},
    {"SES-17 / Astra EU", "GEO", 35786, 0.300,  0.0,   19.2,    0.0,  0.0, RGB(244, 114, 182)},
    {"Inmarsat-6 IOR",    "GEO", 35786, 0.300,  0.0,   63.5,    0.0,  0.0, RGB(244, 114, 182)},
    {"JCSAT-18 APAC",     "GEO", 35786, 0.300,  0.0,  150.0,    0.0,  0.0, RGB(244, 114, 182)}
};
#define GEO_SATELLITE_COUNT ((int)(sizeof(kGeoSatellites) / sizeof(kGeoSatellites[0])))

#endif /* EXOCET_20_GEO_INFRA_DATA_H */
