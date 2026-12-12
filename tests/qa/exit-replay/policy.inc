// Included inside DanmakuRasterHandoffTest, the controller's existing test friend.
// Only a producer-side counterfactual. No image retained and no pending work erased.
using Id = trial::Id;
using Priorities = trial::Priorities;
using Priority = DanmakuTextSpriteCache::RasterPriority;

struct Retry {
    quint64 order;
    bool exited;
};
static inline QHash<Id, Retry> retries;
static inline QSet<Id> exited;
static inline bool deferExited = false;
static inline int opportunity = 0;
static inline int hasOtherActive = 0;
static inline int competing = 0;
static inline int alreadyFull = 0;
static inline int selectedActive = 0;
static inline int selectedRetired = 0;
static inline int selectedWithLiveAlternative = 0;
static inline int liveCount = 0;
static inline int freshCount = 0;
static inline int selectedWithFreshAlternative = 0;
static inline const DanmakuController *owner = nullptr;

static bool left(const DanmakuController &c, Id id) {
    bool active = false;
    for (const auto &item : c.m_items) {
        if (!item.active || item.spriteId != id)
            continue;
        active = true;
        if (item.x + item.widthEstimate > 0 || item.frozen || item.dragging)
            return false;
    }
    return active;
}

static void attach(DanmakuController &c, bool candidate) {
    owner = &c;
    retries.clear();
    exited.clear();
    deferExited = candidate;
    trial::withdraw = [](DanmakuController &source, Id id) {
        require(owner == &source && source.m_textSpriteCache.isPending(id), "withdrawal identity");
        retries.insert(id, {DanmakuSpriteCacheTest::order(source.m_textSpriteCache, id), left(source, id)});
        require(retries.size() <= 12000, "QA retry receipt overflow");
    };
    trial::select = [](DanmakuController &source, Priorities &p) {
        require(owner == &source, "unexpected controller");
        const auto &cache = source.m_textSpriteCache;
        exited.clear();
        for (auto it = retries.begin(); it != retries.end();) {
            if (!cache.isPending(it.key()) || it->order != DanmakuSpriteCacheTest::order(cache, it.key())) {
                it = retries.erase(it);
                continue;
            }
            if (source.m_activeSpriteReferences.contains(it.key()))
                it->exited = left(source, it.key());
            if (it->exited)
                exited.insert(it.key());
            ++it;
        }
        if (exited.isEmpty())
            return;
        ++opportunity;
        liveCount = freshCount = 0;
        int visible = 0;
        for (auto it = p.cbegin(); it != p.cend(); ++it) {
            if (!cache.isPending(it.key()) || exited.contains(it.key()))
                continue;
            ++liveCount;
            if (!retries.contains(it.key()))
                ++freshCount;
            if (it->rank != Priority::Active)
                ++visible;
        }
        if (liveCount)
            ++hasOtherActive;
        if (visible >= 8)
            ++alreadyFull;
        if (liveCount < 8 && liveCount)
            ++competing;
        if (!deferExited || visible >= 8)
            return;
        // Unmodified NearExit/Visible and non-retired Active priorities first.
        // Reify the cache's implicit FIFO suffix to keep it ahead of old retries.
        // Preserve requestOrder within each band. Never skip a non-fitting head.
        for (const auto &[order, id] : DanmakuSpriteCacheTest::pending(cache)) {
            Q_UNUSED(order);
            const bool active = p.contains(id);
            if (exited.contains(id)) {
                require(!active || p.value(id).rank == Priority::Active, "visible demotion");
                p[id] = {Priority::Active, active ? 2.0 : 3.0};
            } else if (!active) {
                p.insert(id, {Priority::Active, 1.0});
            }
        }
    };
    trial::selected = [](const QVector<DanmakuSpriteUpload> &uploads) {
        if (exited.isEmpty())
            return;
        for (const auto &u : uploads)
            if (owner->m_activeSpriteReferences.contains(u.spriteId) && !exited.contains(u.spriteId)) {
                --liveCount;
                if (!retries.contains(u.spriteId))
                    --freshCount;
            }
        for (const auto &u : uploads) {
            if (!exited.contains(u.spriteId))
                continue;
            if (owner->m_activeSpriteReferences.contains(u.spriteId))
                ++selectedActive;
            else
                ++selectedRetired;
            if (liveCount > 0)
                ++selectedWithLiveAlternative;
            if (freshCount > 0)
                ++selectedWithFreshAlternative;
        }
    };
}
