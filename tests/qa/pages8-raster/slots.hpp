// Included only inside qa in a generated, disposable checkout.
// Each array has one writer. Join by sprite after the engine has stopped.
// All relative times use the existing monotonic app clock.
inline bool detail = false;
struct Attempt {
    quint32 sprite = 0;
    qint64 started = 0, ready = 0, withdrawn = 0;
    int reason = 0; // 1: promoted exit displaced active, 2: inactive victim, 3: stale batch
};
struct Production {
    qint64 firstStart = 0, work = 0;
    int count = 0, withdrawn = 0, latest = 0;
};
inline std::array<Production, maxIds + 1> produced{};
inline std::array<Attempt, maxIds * 4 + 1> attempts{};
inline int used = 0, consumerChanges = 0;
inline std::array<qint64, maxIds + 1> taken{};
inline std::array<qint64, maxIds> firstSeen{};
inline qint64 lastSync = 0;

inline void completed(quint32 id, qint64 begin, qint64 elapsed) {
    if (!id || id > maxIds || used >= maxIds * 4)
        qFatal("invalid raster identity or attempt overflow");
    auto &p = produced[id];
    if (p.count != p.withdrawn)
        qFatal("second generation while still owned");
    if (!p.firstStart)
        p.firstStart = begin;
    p.work += elapsed;
    ++p.count;
    p.latest = ++used;
    attempts[used] = {id, begin, now(), 0, 0};
}
inline void withdraw(quint32 id, int reason) {
    if (!id || id > maxIds || produced[id].count != produced[id].withdrawn + 1)
        qFatal("unmatched withdrawal");
    auto &p = produced[id];
    auto &a = attempts[p.latest];
    a.reason = reason;
    a.withdrawn = now();
    ++p.withdrawn;
}
inline void recordTake(quint32 id) {
    if (!id || id > maxIds || taken[id])
        qFatal("unknown or repeated take");
    taken[id] = now();
}
