#include "videoref.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace eng {

namespace {
template <class T>
bool rd(std::ifstream& f, T& v) { f.read(reinterpret_cast<char*>(&v), sizeof(T)); return (bool)f; }
constexpr uint32_t kMagic = 0x44495650;  // "PVID"
}  // namespace

bool VideoRef::open(const std::string& path) {
    close();
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    uint32_t magic = 0, ver = 0, codec = 0, count = 0, fpsm = 0, w = 0, h = 0;
    uint64_t idxOff = 0;
    if (!rd(f, magic) || !rd(f, ver) || !rd(f, codec) || !rd(f, count) || !rd(f, fpsm) || !rd(f, w) || !rd(f, h) || !rd(f, idxOff)) return false;
    if (magic != kMagic || ver != 1 || count == 0 || count > 200000 || w == 0 || h == 0 || w > 8192 || h > 8192 || codec > 1) return false;
    f.seekg(0, std::ios::end);
    uint64_t sz = (uint64_t)f.tellg();
    if (idxOff + (uint64_t)(count + 1) * 8 > sz) return false;
    f.seekg((std::streamoff)idxOff);
    off_.assign((size_t)count + 1, 0);
    for (auto& o : off_) if (!rd(f, o)) { off_.clear(); return false; }
    for (size_t i = 0; i + 1 < off_.size(); i++)
        if (off_[i + 1] < off_[i] || off_[i + 1] > idxOff) { off_.clear(); return false; }
    path_ = path;
    count_ = (int)count; w_ = (int)w; h_ = (int)h; codec_ = (int)codec;
    fps_ = std::max(1.f, (float)fpsm / 1000.f);
    blobs_.assign((size_t)count_, {});
    loaded_.store(0);
    stop_.store(false);
    center_ = 0;
    preload_ = std::thread([this] { preloadMain(); });
    unsigned hc = std::thread::hardware_concurrency();
    int n = (int)std::max(1u, std::min(3u, hc > 2 ? hc / 2 : 1u));
    for (int i = 0; i < n; i++) workers_.emplace_back([this] { workerMain(); });
    return true;
}

void VideoRef::close() {
    stop_.store(true);
    cv_.notify_all();
    if (preload_.joinable()) preload_.join();
    for (auto& t : workers_) if (t.joinable()) t.join();
    workers_.clear();
    std::lock_guard<std::mutex> lk(mu_);
    cache_.clear();
    busy_.clear();
    blobs_.clear();
    blobs_.shrink_to_fit();
    off_.clear();
    count_ = 0;
    loaded_.store(0);
    path_.clear();
}

// Последовательное чтение всего пакета в RAM: быстро, не трогает поток интерфейса.
void VideoRef::preloadMain() {
    std::ifstream f(path_, std::ios::binary);
    if (!f) return;
    for (int i = 0; i < count_ && !stop_.load(); i++) {
        uint64_t a = off_[(size_t)i], b = off_[(size_t)i + 1];
        std::vector<uint8_t>& dst = blobs_[(size_t)i];
        dst.resize((size_t)(b - a));
        f.seekg((std::streamoff)a);
        if (b > a) f.read(reinterpret_cast<char*>(dst.data()), (std::streamsize)(b - a));
        if (!f) { dst.clear(); }
        loaded_.store(i + 1, std::memory_order_release);
        if ((i & 15) == 15) cv_.notify_all();
    }
    cv_.notify_all();
}

bool VideoRef::blob(int idx, std::vector<uint8_t>& out) {
    if (idx < 0 || idx >= count_) return false;
    if (idx < loaded_.load(std::memory_order_acquire)) { out = blobs_[(size_t)idx]; return !out.empty(); }
    std::lock_guard<std::mutex> lk(fileMu_);  // ещё не дочитано: берём прямо из файла
    std::ifstream f(path_, std::ios::binary);
    if (!f) return false;
    uint64_t a = off_[(size_t)idx], b = off_[(size_t)idx + 1];
    out.resize((size_t)(b - a));
    f.seekg((std::streamoff)a);
    if (b > a) f.read(reinterpret_cast<char*>(out.data()), (std::streamsize)(b - a));
    return (bool)f && !out.empty();
}

std::shared_ptr<Image> VideoRef::decode(int idx) {
    std::vector<uint8_t> raw;
    if (!blob(idx, raw)) return nullptr;
    auto im = std::make_shared<Image>();
    if (codec_ == 0) {
        if (raw.size() < (size_t)w_ * h_ * 4) return nullptr;
        im->w = w_; im->h = h_;
        im->rgba.assign(raw.begin(), raw.begin() + (size_t)w_ * h_ * 4);
    } else if (!decodeImage(raw.data(), raw.size(), *im) || im->w <= 0 || im->h <= 0) return nullptr;
    downscaleToMax(*im, maxDim_);
    return im;
}

int VideoRef::targetFrame(float timelineFrame, float frameOffset, float sceneFps) const {
    if (count_ <= 0) return 0;
    float t = (timelineFrame - 1.f - frameOffset) * (fps_ / std::max(1.f, sceneFps));
    int i = (int)std::floor(t + 1e-4f);
    return std::max(0, std::min(count_ - 1, i));
}

void VideoRef::wantLocked(int idx) {
    if (center_ != idx) { center_ = idx; cv_.notify_all(); }
}

// Рабочий поток: берёт ближайший к центру ещё не распакованный кадр окна и выбрасывает всё, что вне окна.
void VideoRef::workerMain() {
    while (!stop_.load()) {
        int pick = -1;
        {
            std::unique_lock<std::mutex> lk(mu_);
            for (auto it = cache_.begin(); it != cache_.end();) {
                if (std::abs(it->first - center_) > radius_) it = cache_.erase(it);
                else ++it;
            }
            for (int d = 0; d <= radius_ && pick < 0; d++) {
                for (int s = 0; s < 2 && pick < 0; s++) {
                    int i = center_ + (s ? -d : d);
                    if (s && d == 0) continue;
                    if (i < 0 || i >= count_) continue;
                    if (cache_.count(i) || std::find(busy_.begin(), busy_.end(), i) != busy_.end()) continue;
                    if (i >= loaded_.load(std::memory_order_acquire) && i > center_ + 2) continue;  // дальние ждут загрузки
                    pick = i;
                }
            }
            if (pick < 0) {
                cv_.wait_for(lk, std::chrono::milliseconds(40));
                continue;
            }
            busy_.push_back(pick);
        }
        std::shared_ptr<Image> im = decode(pick);
        {
            std::lock_guard<std::mutex> lk(mu_);
            busy_.erase(std::remove(busy_.begin(), busy_.end(), pick), busy_.end());
            if (im && std::abs(pick - center_) <= radius_) cache_[pick] = im;
        }
        cv_.notify_all();
    }
}

std::shared_ptr<const Image> VideoRef::get(int idx, int* actual) {
    std::lock_guard<std::mutex> lk(mu_);
    wantLocked(idx);
    auto it = cache_.find(idx);
    if (it != cache_.end()) { if (actual) *actual = idx; return it->second; }
    int best = -1;
    for (auto& kv : cache_) if (best < 0 || std::abs(kv.first - idx) < std::abs(best - idx)) best = kv.first;
    if (best < 0) { if (actual) *actual = -1; return nullptr; }
    if (actual) *actual = best;
    return cache_[best];
}

std::shared_ptr<const Image> VideoRef::getExact(int idx) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        wantLocked(idx);
        auto it = cache_.find(idx);
        if (it != cache_.end()) return it->second;
    }
    std::shared_ptr<Image> im = decode(idx);  // точный кадр нужен сейчас: распаковываем в вызывающем потоке
    if (im) {
        std::lock_guard<std::mutex> lk(mu_);
        if (std::abs(idx - center_) <= radius_) cache_[idx] = im;
    }
    return im;
}

size_t VideoRef::cachedFrames() {
    std::lock_guard<std::mutex> lk(mu_);
    return cache_.size();
}

bool VideoRef::waitWindow(int idx, int ms) {
    auto t0 = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lk(mu_);
        wantLocked(idx);
    }
    while (true) {
        bool full = true;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (int i = std::max(0, idx - radius_); i <= std::min(count_ - 1, idx + radius_); i++)
                if (!cache_.count(i)) { full = false; break; }
        }
        if (full) return true;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() > ms) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

}  // namespace eng
