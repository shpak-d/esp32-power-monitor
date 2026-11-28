#pragma once

namespace TimeConfig {
// Europe/Kyiv: https://data.iana.org/time-zones/tzdb/europe
// Календарний час у повідомленнях; тривалості й далі рахує монотонний лічильник.
constexpr char POSIX_TZ[] = "EET-2EEST,M3.5.0/3,M10.5.0/4";
}
