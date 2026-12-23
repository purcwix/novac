// Std.Date — timestamps are milliseconds since the Unix epoch (same as Std.Chrono.time()).
#include "std_ext.h"
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdlib>
#include <mutex>

namespace novac
{
    using namespace sx;

    static const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    static const char *DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

    // Howard Hinnant's civil-date algorithms
    static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d)
    {
        y -= m <= 2;
        const int64_t era = (y >= 0 ? y : y - 399) / 400;
        const unsigned yoe = (unsigned)(y - era * 400);
        const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + (int64_t)doe - 719468;
    }
    static void civilFromDays(int64_t z, int64_t &y, unsigned &m, unsigned &d)
    {
        z += 719468;
        const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        const unsigned doe = (unsigned)(z - era * 146097);
        const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        y = (int64_t)yoe + era * 400;
        const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const unsigned mp = (5 * doy + 2) / 153;
        d = doy - (153 * mp + 2) / 5 + 1;
        m = mp < 10 ? mp + 3 : mp - 9;
        y += m <= 2;
    }
    static bool isLeap(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
    static int daysInMonth(int64_t y, int m)
    {
        static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        return (m == 2 && isLeap(y)) ? 29 : dm[m - 1];
    }
    static double floorDiv(double a, double b) { return std::floor(a / b); }

    struct Parts
    {
        int64_t year = 1970;
        int month = 1, day = 1, hour = 0, minute = 0, second = 0, ms = 0;
        int weekday = 4;
        int yearday = 1;
        int offset = 0; // minutes east of UTC
    };

    // ms (already shifted by offset) -> broken-down
    static Parts breakDown(double localMs, int offsetMin)
    {
        Parts p;
        double days = floorDiv(localMs, 86400000.0);
        double rem = localMs - days * 86400000.0;
        int64_t y;
        unsigned m, d;
        civilFromDays((int64_t)days, y, m, d);
        p.year = y; p.month = (int)m; p.day = (int)d;
        p.hour = (int)(rem / 3600000); rem -= p.hour * 3600000.0;
        p.minute = (int)(rem / 60000); rem -= p.minute * 60000.0;
        p.second = (int)(rem / 1000); rem -= p.second * 1000.0;
        p.ms = (int)rem;
        int64_t wd = ((int64_t)days + 4) % 7;
        p.weekday = (int)(wd < 0 ? wd + 7 : wd);
        p.yearday = (int)(days - (double)daysFromCivil(y, 1, 1)) + 1;
        p.offset = offsetMin;
        return p;
    }

    static double composeUtc(int64_t y, int64_t mo, int64_t d, double h, double mi, double s, double ms)
    {
        // normalize months overflow
        int64_t m0 = mo - 1;
        y += (int64_t)floorDiv((double)m0, 12.0);
        m0 = ((m0 % 12) + 12) % 12;
        double days = (double)daysFromCivil(y, (unsigned)(m0 + 1), 1) + (double)(d - 1);
        return days * 86400000.0 + h * 3600000.0 + mi * 60000.0 + s * 1000.0 + ms;
    }

    // ── time zone offsets ────────────────────────────────────────────────────
    static std::mutex tzMutex;

    static int offsetForLocal(double utcMs, const std::string &tz)
    {
        time_t t = (time_t)floorDiv(utcMs, 1000.0);
        std::lock_guard<std::mutex> lk(tzMutex);
        std::string saved;
        bool hadTz = false;
        if (!tz.empty())
        {
            const char *old = std::getenv("TZ");
            if (old) { saved = old; hadTz = true; }
#ifdef _WIN32
            _putenv_s("TZ", tz.c_str());
            _tzset();
#else
            setenv("TZ", tz.c_str(), 1);
            tzset();
#endif
        }
        struct tm lt;
#ifdef _WIN32
        localtime_s(&lt, &t);
#else
        localtime_r(&t, &lt);
#endif
        double asUtc = composeUtc(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec, 0);
        int off = (int)std::llround((asUtc - (double)t * 1000.0) / 60000.0);
        if (!tz.empty())
        {
#ifdef _WIN32
            _putenv_s("TZ", hadTz ? saved.c_str() : "");
            _tzset();
#else
            if (hadTz) setenv("TZ", saved.c_str(), 1); else unsetenv("TZ");
            tzset();
#endif
        }
        return off;
    }

    // options: {utc:true} | {offset: minutes} | {tz:"Europe/Paris"} ; default local time
    static int resolveOffset(double utcMs, const Val &opts, std::string *label = nullptr)
    {
        if (opts && opts.isObject())
        {
            if (optBool(opts, "utc", false)) { if (label) *label = "UTC"; return 0; }
            Val o = getk(opts, "offset");
            if (o && o.isNumber()) return (int)o.asNumber();
            std::string tz = optStr(opts, "tz");
            if (!tz.empty()) { if (label) *label = tz; return offsetForLocal(utcMs, tz); }
        }
        return offsetForLocal(utcMs, "");
    }

    static std::string pad(long long v, int w)
    {
        std::string s = std::to_string(v < 0 ? -v : v);
        while ((int)s.size() < w) s = "0" + s;
        return v < 0 ? "-" + s : s;
    }
    static std::string offStr(int off, bool colon)
    {
        char sign = off < 0 ? '-' : '+';
        int a = std::abs(off);
        return std::string(1, sign) + pad(a / 60, 2) + (colon ? ":" : "") + pad(a % 60, 2);
    }

    static std::string formatDate(double ms, const std::string &fmt, int off)
    {
        Parts p = breakDown(ms + off * 60000.0, off);
        std::string f = fmt;
        if (f == "iso") f = "YYYY-MM-DDTHH:mm:ss.SSSZ";
        else if (f == "date") f = "YYYY-MM-DD";
        else if (f == "time") f = "HH:mm:ss";
        else if (f == "datetime") f = "YYYY-MM-DD HH:mm:ss";
        else if (f == "rfc2822") f = "ddd, DD MMM YYYY HH:mm:ss ZZ";
        else if (f == "http") f = "ddd, DD MMM YYYY HH:mm:ss [GMT]";
        std::string out;
        for (size_t i = 0; i < f.size();)
        {
            auto starts = [&](const char *t) { return f.compare(i, strlen(t), t) == 0; };
            if (f[i] == '[')
            {
                size_t e = f.find(']', i);
                if (e == std::string::npos) { out += f.substr(i); break; }
                out += f.substr(i + 1, e - i - 1);
                i = e + 1;
            }
            else if (starts("YYYY")) { out += pad(p.year, 4); i += 4; }
            else if (starts("YY")) { out += pad(p.year % 100, 2); i += 2; }
            else if (starts("MMMM")) { out += MONTHS[p.month - 1]; i += 4; }
            else if (starts("MMM")) { out += std::string(MONTHS[p.month - 1]).substr(0, 3); i += 3; }
            else if (starts("MM")) { out += pad(p.month, 2); i += 2; }
            else if (starts("M")) { out += std::to_string(p.month); i += 1; }
            else if (starts("DD")) { out += pad(p.day, 2); i += 2; }
            else if (starts("D")) { out += std::to_string(p.day); i += 1; }
            else if (starts("dddd")) { out += DAYS[p.weekday]; i += 4; }
            else if (starts("ddd")) { out += std::string(DAYS[p.weekday]).substr(0, 3); i += 3; }
            else if (starts("HH")) { out += pad(p.hour, 2); i += 2; }
            else if (starts("H")) { out += std::to_string(p.hour); i += 1; }
            else if (starts("hh")) { out += pad(p.hour % 12 == 0 ? 12 : p.hour % 12, 2); i += 2; }
            else if (starts("h")) { out += std::to_string(p.hour % 12 == 0 ? 12 : p.hour % 12); i += 1; }
            else if (starts("mm")) { out += pad(p.minute, 2); i += 2; }
            else if (starts("m")) { out += std::to_string(p.minute); i += 1; }
            else if (starts("ss")) { out += pad(p.second, 2); i += 2; }
            else if (starts("s")) { out += std::to_string(p.second); i += 1; }
            else if (starts("SSS")) { out += pad(p.ms, 3); i += 3; }
            else if (starts("A")) { out += p.hour < 12 ? "AM" : "PM"; i += 1; }
            else if (starts("a")) { out += p.hour < 12 ? "am" : "pm"; i += 1; }
            else if (starts("ZZ")) { out += offStr(off, false); i += 2; }
            else if (starts("Z")) { out += off == 0 ? "Z" : offStr(off, true); i += 1; }
            else if (starts("X")) { out += std::to_string((long long)floorDiv(ms, 1000.0)); i += 1; }
            else if (starts("x")) { out += std::to_string((long long)ms); i += 1; }
            else { out += f[i]; i += 1; }
        }
        return out;
    }

    static int monthFromName(const std::string &s)
    {
        std::string l = toLowerAscii(s).substr(0, 3);
        for (int i = 0; i < 12; i++)
            if (toLowerAscii(std::string(MONTHS[i]).substr(0, 3)) == l) return i + 1;
        return 0;
    }

    // parse ISO-8601 and RFC-2822-ish strings; returns false if unrecognized
    static bool parseDate(const std::string &in, double &outMs, const Val &opts)
    {
        std::string s = in;
        while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
        size_t st = 0;
        while (st < s.size() && isspace((unsigned char)s[st])) st++;
        s = s.substr(st);
        int Y = 0, M = 1, D = 1, h = 0, mi = 0, sec = 0, msv = 0;
        int n = 0;
        bool haveOff = false;
        int off = 0;
        const char *c = s.c_str();
        if (sscanf(c, "%4d-%2d-%2d%n", &Y, &M, &D, &n) == 3 && n == 10)
        {
            const char *r = c + n;
            if (*r == 'T' || *r == 't' || *r == ' ')
            {
                r++;
                int k = 0;
                if (sscanf(r, "%2d:%2d%n", &h, &mi, &k) != 2) return false;
                r += k;
                if (*r == ':')
                {
                    r++;
                    if (sscanf(r, "%2d%n", &sec, &k) != 1) return false;
                    r += k;
                    if (*r == '.' || *r == ',')
                    {
                        r++;
                        int digits = 0;
                        double frac = 0, scale = 100;
                        while (isdigit((unsigned char)*r)) { if (digits < 3) { frac += (*r - '0') * scale; scale /= 10; } digits++; r++; }
                        msv = (int)frac;
                    }
                }
                if (*r == 'Z' || *r == 'z') { haveOff = true; off = 0; r++; }
                else if (*r == '+' || *r == '-')
                {
                    int sign = *r == '-' ? -1 : 1, oh = 0, om = 0;
                    r++;
                    if (sscanf(r, "%2d:%2d", &oh, &om) < 2 && sscanf(r, "%2d%2d", &oh, &om) < 1) return false;
                    haveOff = true;
                    off = sign * (oh * 60 + om);
                    r += strlen(r);
                }
            }
            while (isspace((unsigned char)*r)) r++;
            if (*r) return false;
        }
        else
        {
            // RFC 2822: [Tue, ]03 Nov 2026 12:00:00 [GMT|+0100]
            std::string t = s;
            size_t comma = t.find(',');
            if (comma != std::string::npos) t = t.substr(comma + 1);
            char mon[16] = {0}, zone[16] = {0};
            int cnt = sscanf(t.c_str(), " %d %15s %d %d:%d:%d %15s", &D, mon, &Y, &h, &mi, &sec, zone);
            if (cnt < 4) { cnt = sscanf(t.c_str(), " %d %15s %d", &D, mon, &Y); if (cnt < 3) return false; }
            M = monthFromName(mon);
            if (!M) return false;
            if (zone[0])
            {
                std::string z = zone;
                if (z == "GMT" || z == "UTC" || z == "Z") { haveOff = true; off = 0; }
                else if ((z[0] == '+' || z[0] == '-') && z.size() == 5)
                {
                    haveOff = true;
                    off = (z[0] == '-' ? -1 : 1) * (std::stoi(z.substr(1, 2)) * 60 + std::stoi(z.substr(3, 2)));
                }
            }
        }
        if (M < 1 || M > 12 || D < 1 || D > daysInMonth(Y, M) || h > 24 || mi > 59 || sec > 60) return false;
        double utcAsLocal = composeUtc(Y, M, D, h, mi, sec, msv);
        if (haveOff) outMs = utcAsLocal - off * 60000.0;
        else
        {
            // no offset in the text: interpret in the requested zone (default local)
            int guess = resolveOffset(utcAsLocal, opts);
            double cand = utcAsLocal - guess * 60000.0;
            int again = resolveOffset(cand, opts);
            outMs = utcAsLocal - again * 60000.0;
        }
        return true;
    }

    static double addUnits(double ms, const Val &spec, const Val &opts)
    {
        int off = resolveOffset(ms, opts);
        Parts p = breakDown(ms + off * 60000.0, off);
        int64_t y = p.year + (int64_t)optNum(spec, "years", 0);
        int64_t mo = p.month + (int64_t)optNum(spec, "months", 0);
        // clamp day to the target month's length (Jan 31 + 1 month = Feb 28/29)
        int64_t yy = y + (int64_t)floorDiv((double)(mo - 1), 12.0);
        int mm = (int)(((mo - 1) % 12 + 12) % 12) + 1;
        int d = std::min(p.day, daysInMonth(yy, mm));
        double local = composeUtc(y, mo, d, p.hour, p.minute, p.second, p.ms);
        local += optNum(spec, "weeks", 0) * 7 * 86400000.0 + optNum(spec, "days", 0) * 86400000.0;
        double utc = local - off * 60000.0;
        // hours/minutes/seconds/ms are exact durations
        utc += optNum(spec, "hours", 0) * 3600000.0 + optNum(spec, "minutes", 0) * 60000.0 + optNum(spec, "seconds", 0) * 1000.0 + optNum(spec, "ms", 0);
        return utc;
    }

    static double startOf(double ms, const std::string &unit, const Val &opts, bool end)
    {
        int off = resolveOffset(ms, opts);
        Parts p = breakDown(ms + off * 60000.0, off);
        double local;
        if (unit == "year") local = composeUtc(p.year + (end ? 1 : 0), 1, 1, 0, 0, 0, 0);
        else if (unit == "month") local = composeUtc(p.year, p.month + (end ? 1 : 0), 1, 0, 0, 0, 0);
        else if (unit == "week") local = composeUtc(p.year, p.month, p.day - p.weekday + (end ? 7 : 0), 0, 0, 0, 0);
        else if (unit == "day") local = composeUtc(p.year, p.month, p.day + (end ? 1 : 0), 0, 0, 0, 0);
        else if (unit == "hour") local = composeUtc(p.year, p.month, p.day, p.hour + (end ? 1 : 0), 0, 0, 0);
        else if (unit == "minute") local = composeUtc(p.year, p.month, p.day, p.hour, p.minute + (end ? 1 : 0), 0, 0);
        else if (unit == "second") local = composeUtc(p.year, p.month, p.day, p.hour, p.minute, p.second + (end ? 1 : 0), 0);
        else return ms;
        double utc = local - off * 60000.0;
        return end ? utc - 1 : utc;
    }

    static Val partsObj(double ms, const Val &opts)
    {
        std::string label;
        int off = resolveOffset(ms, opts, &label);
        Parts p = breakDown(ms + off * 60000.0, off);
        Val o = makeObj();
        put(o, "year", (double)p.year);
        put(o, "month", p.month);
        put(o, "day", p.day);
        put(o, "hour", p.hour);
        put(o, "minute", p.minute);
        put(o, "second", p.second);
        put(o, "ms", p.ms);
        put(o, "weekday", p.weekday);
        put(o, "yearday", p.yearday);
        put(o, "offset", off);
        return o;
    }

    void regDate(StdCtx &c)
    {
        Val D = ns(c, "Date");
        auto fail = c.fail;

        def(D, "now", [](ValVec, auto) -> Val {
            return nova_num((double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); });

        // make(year, month, day=1, hour=0, minute=0, second=0, ms=0, opts) — month is 1-12; overflow rolls over
        def(D, "make", [](ValVec a, auto) -> Val {
            Val opts = a.size() > 7 ? a[7] : nullptr;
            double local = composeUtc((int64_t)num(a, 0, 1970), (int64_t)num(a, 1, 1), (int64_t)num(a, 2, 1), num(a, 3), num(a, 4), num(a, 5), num(a, 6));
            int guess = resolveOffset(local, opts);
            double cand = local - guess * 60000.0;
            int again = resolveOffset(cand, opts);
            return nova_num(local - again * 60000.0); });

        // parse(text, opts?) -> ms or null. ISO-8601 and RFC-2822. Text without an offset uses opts (local by default)
        def(D, "parse", [](ValVec a, auto) -> Val {
            double ms;
            if (!parseDate(str(a, 0), ms, a.size() > 1 ? a[1] : nullptr)) return nova_null();
            return nova_num(ms); });

        // format(ms, fmt="iso", opts?)  tokens: YYYY YY MMMM MMM MM M DD D dddd ddd HH H hh h mm m ss s SSS A a Z ZZ X x [literal]
        def(D, "format", [](ValVec a, auto) -> Val {
            double ms = a.empty() || !a[0].isNumber() ? 0 : a[0].asNumber();
            Val opts = a.size() > 2 ? a[2] : nullptr;
            return nova_str(formatDate(ms, str(a, 1, "iso"), resolveOffset(ms, opts))); });

        def(D, "parts", [](ValVec a, auto) -> Val { return partsObj(num(a, 0), a.size() > 1 ? a[1] : nullptr); });

        // add(ms, {years, months, weeks, days, hours, minutes, seconds, ms}, opts?)
        def(D, "add", [](ValVec a, auto) -> Val { return nova_num(addUnits(num(a, 0), a.size() > 1 ? a[1] : nullptr, a.size() > 2 ? a[2] : nullptr)); });

        // diff(a, b, unit="ms") -> a - b in the unit (fractional)
        def(D, "diff", [fail](ValVec a, auto) -> Val {
            double d = num(a, 0) - num(a, 1);
            std::string u = str(a, 2, "ms");
            if (u == "ms") return nova_num(d);
            if (u == "second" || u == "seconds") return nova_num(d / 1000);
            if (u == "minute" || u == "minutes") return nova_num(d / 60000);
            if (u == "hour" || u == "hours") return nova_num(d / 3600000);
            if (u == "day" || u == "days") return nova_num(d / 86400000);
            if (u == "week" || u == "weeks") return nova_num(d / (7 * 86400000.0));
            if (u == "month" || u == "months" || u == "year" || u == "years")
            {
                Val utc = nova_obj();
                utc->obj->set("utc", nova_bool(true));
                Parts x = breakDown(num(a, 0), 0), y = breakDown(num(a, 1), 0);
                double months = (double)(x.year - y.year) * 12 + (x.month - y.month);
                double anchor = addUnits(num(a, 1), [&] { Val s = nova_obj(); s->obj->set("months", nova_num((double)(long long)months)); return s; }(), utc);
                double span = num(a, 0) - anchor;
                if (months > 0 && span < 0) months -= 1; else if (months < 0 && span > 0) months += 1;
                return nova_num((u[0] == 'y') ? months / 12 : months);
            }
            fail("Std.Date.diff: unknown unit '" + u + "'");
            return nova_null(); });

        def(D, "startOf", [](ValVec a, auto) -> Val { return nova_num(startOf(num(a, 0), str(a, 1, "day"), a.size() > 2 ? a[2] : nullptr, false)); });
        def(D, "endOf", [](ValVec a, auto) -> Val { return nova_num(startOf(num(a, 0), str(a, 1, "day"), a.size() > 2 ? a[2] : nullptr, true)); });
        def(D, "isLeapYear", [](ValVec a, auto) -> Val { return nova_bool(isLeap((int64_t)num(a, 0))); });
        def(D, "daysInMonth", [fail](ValVec a, auto) -> Val {
            int m = (int)num(a, 1);
            if (m < 1 || m > 12) fail("Std.Date.daysInMonth: month must be 1-12");
            return nova_num(daysInMonth((int64_t)num(a, 0), m)); });
        def(D, "weekday", [](ValVec a, auto) -> Val { Parts p = breakDown(num(a, 0) + resolveOffset(num(a, 0), a.size() > 1 ? a[1] : nullptr) * 60000.0, 0); return nova_num(p.weekday); });
        def(D, "dayName", [](ValVec a, auto) -> Val { int d = (int)num(a, 0); return nova_str(DAYS[((d % 7) + 7) % 7]); });
        def(D, "monthName", [](ValVec a, auto) -> Val { int m = (int)num(a, 0); return nova_str(MONTHS[(((m - 1) % 12) + 12) % 12]); });
        def(D, "isoWeek", [](ValVec a, auto) -> Val {
            Val opts = a.size() > 1 ? a[1] : nullptr;
            double ms = num(a, 0);
            Parts p = breakDown(ms + resolveOffset(ms, opts) * 60000.0, 0);
            int wd = p.weekday == 0 ? 7 : p.weekday;
            int week = (p.yearday - wd + 10) / 7;
            int64_t year = p.year;
            if (week < 1) { year--; week = (p.yearday + (isLeap(year) ? 366 : 365) - wd + 10) / 7; }
            Val o = makeObj();
            // week 53 only exists if Dec 28 falls in it
            if (week == 53)
            {
                int dec28wd = (int)(((daysFromCivil(year, 12, 28) + 4) % 7 + 7) % 7);
                dec28wd = dec28wd == 0 ? 7 : dec28wd;
                int dec28yd = isLeap(year) ? 366 - 3 : 365 - 3;
                if ((dec28yd - dec28wd + 10) / 7 != 53) { week = 1; year++; }
            }
            put(o, "year", (double)year);
            put(o, "week", week);
            return o; });
        // offset(ms, opts?) -> minutes east of UTC for local time or {tz}
        def(D, "offset", [](ValVec a, auto) -> Val { return nova_num(resolveOffset(num(a, 0), a.size() > 1 ? a[1] : nullptr)); });
        def(D, "toDays", [](ValVec a, auto) -> Val { return nova_num(floorDiv(num(a, 0), 86400000.0)); });
        def(D, "fromUnix", [](ValVec a, auto) -> Val { return nova_num(num(a, 0) * 1000.0); });
        def(D, "toUnix", [](ValVec a, auto) -> Val { return nova_num(floorDiv(num(a, 0), 1000.0)); });
        def(D, "isValid", [](ValVec a, auto) -> Val { double ms; return nova_bool(parseDate(str(a, 0), ms, nullptr)); });

        // relative(ms, base=now) -> "3 hours ago" / "in 2 days"
        def(D, "relative", [](ValVec a, auto) -> Val {
            double now = a.size() > 1 && a[1].isNumber() ? a[1].asNumber()
                         : (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            double d = num(a, 0) - now;
            bool future = d > 0;
            double s = std::fabs(d) / 1000;
            struct U { double secs; const char *name; };
            static const U units[] = {{31536000, "year"}, {2592000, "month"}, {604800, "week"}, {86400, "day"}, {3600, "hour"}, {60, "minute"}};
            if (s < 45) return nova_str("just now");
            for (auto &u : units)
                if (s >= u.secs * (u.secs <= 60 ? 0.75 : 1))
                {
                    long long n = (long long)std::llround(s / u.secs);
                    if (n < 1) n = 1;
                    std::string t = std::to_string(n) + " " + u.name + (n == 1 ? "" : "s");
                    return nova_str(future ? "in " + t : t + " ago");
                }
            return nova_str("just now"); });
    }
} // namespace novac
