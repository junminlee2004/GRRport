// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>

#include "common/logging/log.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/libs.h"
#include "core/libraries/rtc/rtc.h"
#include "core/libraries/rtc/rtc_error.h"

namespace Libraries::Rtc {

int PS4_SYSV_ABI sceRtcCheckValid(OrbisRtcDateTime* pTime) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTime == nullptr)
        return ORBIS_RTC_ERROR_INVALID_POINTER;

    if (pTime->year == 0 || pTime->year > 9999)
        return ORBIS_RTC_ERROR_INVALID_YEAR;

    if (pTime->month == 0 || pTime->month > 12)
        return ORBIS_RTC_ERROR_INVALID_MONTH;

    if (pTime->day == 0)
        return ORBIS_RTC_ERROR_INVALID_DAY;

    using namespace std::chrono;
    year chronoYear = year(pTime->year);
    month chronoMonth = month(pTime->month);
    int lastDay =
        static_cast<int>(unsigned(year_month_day_last{chronoYear / chronoMonth / last}.day()));

    if (pTime->day > lastDay)
        return ORBIS_RTC_ERROR_INVALID_DAY;

    if (pTime->hour >= 24)
        return ORBIS_RTC_ERROR_INVALID_HOUR;

    if (pTime->minute >= 60)
        return ORBIS_RTC_ERROR_INVALID_MINUTE;

    if (pTime->second >= 60)
        return ORBIS_RTC_ERROR_INVALID_SECOND;

    if (pTime->microsecond >= 1000000)
        return ORBIS_RTC_ERROR_INVALID_MICROSECOND;

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceRtcGetCurrentNetworkTick(OrbisRtcTick* pTick) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTick == nullptr)
        return ORBIS_RTC_ERROR_INVALID_POINTER;

    Kernel::OrbisKernelTimespec clocktime;
    int returnValue = Kernel::sceKernelClockGettime(Kernel::ORBIS_CLOCK_REALTIME, &clocktime);

    if (returnValue == ORBIS_OK) {
        pTick->tick = clocktime.tv_nsec / 1000 + clocktime.tv_sec * 1000000 + UNIX_EPOCH_TICKS;
    } else {
        return ORBIS_RTC_ERROR_NOT_INITIALIZED;
    }

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceRtcGetCurrentTick(OrbisRtcTick* pTick) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTick == nullptr)
        return ORBIS_RTC_ERROR_DATETIME_UNINITIALIZED;

    Kernel::OrbisKernelTimespec clocktime;
    int returnValue = Kernel::sceKernelClockGettime(Kernel::ORBIS_CLOCK_REALTIME, &clocktime);

    if (returnValue >= 0) {
        pTick->tick = clocktime.tv_nsec / 1000 + clocktime.tv_sec * 1000000 + UNIX_EPOCH_TICKS;
    }

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceRtcGetTick(OrbisRtcDateTime* pTime, OrbisRtcTick* pTick) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTime == nullptr || pTick == nullptr)
        return ORBIS_RTC_ERROR_INVALID_POINTER;

    int isTimeValid = sceRtcCheckValid(pTime);
    if (isTimeValid != 0)
        return isTimeValid;

    if (pTime->month > 2) {
        pTime->month -= 3;
    } else {
        pTime->month += 9;
        pTime->year -= 1;
    }

    int c = pTime->year / 100;
    int ya = pTime->year - 100 * c;

    u64 days;
    u64 msec;

    days = ((146097 * c) >> 2) + ((1461 * ya) >> 2) + (153 * pTime->month + 2) / 5 + pTime->day;
    days -= 307;
    days *= 86400000000;

    msec = pTime->hour * 3600000000 + pTime->minute * 60000000 + pTime->second * 1000000 +
           pTime->microsecond;

    pTick->tick = days + msec;

    return ORBIS_OK;
}

int GetMonthFromString(std::string monthStr) {
    if (monthStr == "Jan")
        return 1;

    if (monthStr == "Feb")
        return 2;

    if (monthStr == "Mar")
        return 3;

    if (monthStr == "Apr")
        return 4;

    if (monthStr == "May")
        return 5;

    if (monthStr == "Jun")
        return 6;

    if (monthStr == "Jul")
        return 7;

    if (monthStr == "Aug")
        return 8;

    if (monthStr == "Sep")
        return 9;

    if (monthStr == "Oct")
        return 10;

    if (monthStr == "Nov")
        return 11;

    if (monthStr == "Dec")
        return 12;

    return 1;
}

int PS4_SYSV_ABI sceRtcParseDateTime(OrbisRtcTick* pTickUtc, const char* pszDateTime) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTickUtc == nullptr || pszDateTime == nullptr)
        return ORBIS_RTC_ERROR_INVALID_POINTER;

    std::string dateTimeString = std::string(pszDateTime);

    char formatKey = dateTimeString[19];
    OrbisRtcDateTime dateTime;

    if (formatKey == 'Z' || formatKey == '-' || formatKey == '+' || formatKey == '.') {
        // RFC3339
        sceRtcParseRFC3339(pTickUtc, pszDateTime);
    } else if (formatKey == ':') {
        // RFC2822
        dateTime.day = std::stoi(dateTimeString.substr(5, 2));
        dateTime.month = GetMonthFromString(dateTimeString.substr(8, 3));
        dateTime.year = std::stoi(dateTimeString.substr(12, 4));
        dateTime.hour = std::stoi(dateTimeString.substr(17, 2));
        dateTime.minute = std::stoi(dateTimeString.substr(20, 2));
        dateTime.second = std::stoi(dateTimeString.substr(23, 2));
        dateTime.microsecond = 0;

        sceRtcGetTick(&dateTime, pTickUtc);

        if (dateTimeString[26] == '+') {
            int timeZoneOffset = std::stoi(dateTimeString.substr(27, 2)) * 60;
            timeZoneOffset += std::stoi(dateTimeString.substr(29, 2));
            sceRtcTickAddMinutes(pTickUtc, pTickUtc, timeZoneOffset);
        } else if (dateTimeString[26] == '-') {
            int timeZoneOffset = std::stoi(dateTimeString.substr(27, 2)) * 60;
            timeZoneOffset += std::stoi(dateTimeString.substr(29, 2));
            timeZoneOffset *= -1;
            sceRtcTickAddMinutes(pTickUtc, pTickUtc, timeZoneOffset);
        }

    } else {
        // asctime
        dateTime.month = GetMonthFromString(dateTimeString.substr(4, 3));
        dateTime.day = std::stoi(dateTimeString.substr(8, 2));
        dateTime.hour = std::stoi(dateTimeString.substr(11, 2));
        dateTime.minute = std::stoi(dateTimeString.substr(14, 2));
        dateTime.second = std::stoi(dateTimeString.substr(17, 2));
        dateTime.year = std::stoi(dateTimeString.substr(20, 4));
        dateTime.microsecond = 0;

        sceRtcGetTick(&dateTime, pTickUtc);
    }

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceRtcParseRFC3339(OrbisRtcTick* pTickUtc, const char* pszDateTime) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTickUtc == nullptr || pszDateTime == nullptr)
        return ORBIS_RTC_ERROR_INVALID_POINTER;

    std::string dateTimeString = std::string(pszDateTime);

    OrbisRtcDateTime dateTime;
    dateTime.year = std::stoi(dateTimeString.substr(0, 4));
    dateTime.month = std::stoi(dateTimeString.substr(5, 2));
    dateTime.day = std::stoi(dateTimeString.substr(8, 2));
    dateTime.hour = std::stoi(dateTimeString.substr(11, 2));
    dateTime.minute = std::stoi(dateTimeString.substr(14, 2));
    dateTime.second = std::stoi(dateTimeString.substr(17, 2));
    s32 timezone_pos = 22;
    if (dateTimeString[19] == '.') {
        dateTime.microsecond = std::stoi(dateTimeString.substr(20, 2));
    } else {
        timezone_pos = 19;
        dateTime.microsecond = 0;
    }

    sceRtcGetTick(&dateTime, pTickUtc);

    if (dateTimeString[timezone_pos] != 'Z') {
        if (dateTimeString[timezone_pos] == '-') {
            int timeZoneOffset = std::stoi(dateTimeString.substr(timezone_pos + 1, 2)) * 60;
            timeZoneOffset += std::stoi(dateTimeString.substr(timezone_pos + 4, 2));
            timeZoneOffset *= -1;
            sceRtcTickAddMinutes(pTickUtc, pTickUtc, timeZoneOffset);
        } else if (dateTimeString[timezone_pos] == '+') {
            int timeZoneOffset = std::stoi(dateTimeString.substr(timezone_pos + 1, 2)) * 60;
            timeZoneOffset += std::stoi(dateTimeString.substr(timezone_pos + 4, 2));
            sceRtcTickAddMinutes(pTickUtc, pTickUtc, timeZoneOffset);
        }
    }

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceRtcTickAddMinutes(OrbisRtcTick* pTick1, OrbisRtcTick* pTick2, int64_t lAdd) {
    LOG_TRACE(Lib_Rtc, "called");

    if (pTick1 == nullptr || pTick2 == nullptr)
        return ORBIS_RTC_ERROR_INVALID_POINTER;

    pTick1->tick = (lAdd * 60000000) + pTick2->tick;

    return ORBIS_OK;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("zO9UL3qIINQ", "libSceRtc", 1, "libSceRtc", sceRtcGetCurrentNetworkTick);
    LIB_FUNCTION("18B2NS1y9UU", "libSceRtc", 1, "libSceRtc", sceRtcGetCurrentTick);
    LIB_FUNCTION("NxEI1KByvCI", "libSceRtc", 1, "libSceRtc", sceRtcParseDateTime);
    LIB_FUNCTION("99bMGglFW3I", "libSceRtc", 1, "libSceRtc", sceRtcParseRFC3339);
};

} // namespace Libraries::Rtc
