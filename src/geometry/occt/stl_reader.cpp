#include "stl_reader.hpp"

#include "geometry/occt/path.hpp"

#include <Message_ProgressScope.hxx>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
// windows.h comes from windows_prelude.hpp (WIN32_LEAN_AND_MEAN).
#else
#include <atomic>
#include <csignal>
#include <fcntl.h>
#include <functional>
#include <mutex>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace geometry::occt
{
    namespace
    {
        static_assert(std::endian::native == std::endian::little, "binary STL is little-endian");

        constexpr std::size_t kHeaderSize = 84; // 80-byte comment + uint32 triangle count
        constexpr std::size_t kFacetSize  = 50; // normal, 3 vertices (12 floats), uint16 attribute
        constexpr std::size_t kNormalSize = 12;
        constexpr std::size_t kVertexSize = 12;

        // A read-only view of a whole file.
        class MappedFile
        {
          public:
            explicit MappedFile(const std::filesystem::path& path)
            {
#if defined(_WIN32)
                _file = CreateFileW(path.wstring().c_str(), GENERIC_READ,
                                    // As permissive as the CRT's fopen (RWStl): another program
                                    // may hold the file open for writing (OneDrive, a slicer).
                                    // Truncating it is refused while it is mapped.
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
                LARGE_INTEGER size{};
                if (_file == INVALID_HANDLE_VALUE || !GetFileSizeEx(_file, &size))
                    fail(path);
                _size = static_cast<std::size_t>(size.QuadPart);
                if (_size == 0)
                    return;
                _mapping = CreateFileMappingW(_file, nullptr, PAGE_READONLY, 0, 0, nullptr);
                if (_mapping == nullptr)
                    fail(path);
                _data = static_cast<unsigned char*>(MapViewOfFile(_mapping, FILE_MAP_READ, 0, 0, 0));
                if (_data == nullptr)
                    fail(path);
                _stamp = stamp();
#else
                // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer): each platform opens its own handle here
                _fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
                struct stat info{};
                if (_fd < 0 || ::fstat(_fd, &info) != 0)
                    fail(path);
                _size = static_cast<std::size_t>(info.st_size);
                if (_size == 0)
                    return;
                void* const data = ::mmap(nullptr, _size, PROT_READ, MAP_PRIVATE, _fd, 0);
                if (data == MAP_FAILED)
                    fail(path);
                _data  = static_cast<unsigned char*>(data);
                _stamp = stamp();
#endif
            }

            ~MappedFile()
            {
                release();
            }

            MappedFile(const MappedFile&)            = delete;
            MappedFile& operator=(const MappedFile&) = delete;
            MappedFile(MappedFile&&)                 = delete;
            MappedFile& operator=(MappedFile&&)      = delete;

            [[nodiscard]] const unsigned char* data() const noexcept
            {
                return _data;
            }

            // The mapping itself, for BusGuard (which may replace its pages).
            [[nodiscard]] unsigned char* mapping() const noexcept
            {
                return _data;
            }

            [[nodiscard]] std::size_t size() const noexcept
            {
                return _size;
            }

            /** @brief Whether another program changed the file (size or modification time) since it was mapped. */
            [[nodiscard]] bool changedSinceMapped() const noexcept
            {
                return stamp() != _stamp;
            }

          private:
            using Stamp = std::array<std::int64_t, 3>; // size, modification time (s, ns)

            [[nodiscard]] Stamp stamp() const noexcept
            {
#if defined(_WIN32)
                BY_HANDLE_FILE_INFORMATION info{};
                if (_file == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(_file, &info))
                    return {-1, -1, -1};
                return {static_cast<std::int64_t>((static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow),
                        static_cast<std::int64_t>(info.ftLastWriteTime.dwHighDateTime),
                        static_cast<std::int64_t>(info.ftLastWriteTime.dwLowDateTime)};
#else
                struct stat info{};
                if (_fd < 0 || ::fstat(_fd, &info) != 0)
                    return {-1, -1, -1};
#if defined(__APPLE__)
                return {static_cast<std::int64_t>(info.st_size), static_cast<std::int64_t>(info.st_mtimespec.tv_sec),
                        static_cast<std::int64_t>(info.st_mtimespec.tv_nsec)};
#else
                return {static_cast<std::int64_t>(info.st_size), static_cast<std::int64_t>(info.st_mtim.tv_sec),
                        static_cast<std::int64_t>(info.st_mtim.tv_nsec)};
#endif
#endif
            }

            [[noreturn]] void fail(const std::filesystem::path& path)
            {
                release();
                throw std::runtime_error("Cannot read STL file: " + toUtf8(path));
            }

            void release() noexcept
            {
#if defined(_WIN32)
                if (_data != nullptr)
                    UnmapViewOfFile(_data);
                if (_mapping != nullptr)
                    CloseHandle(_mapping);
                if (_file != INVALID_HANDLE_VALUE)
                    CloseHandle(_file);
                _mapping = nullptr;
                _file    = INVALID_HANDLE_VALUE;
#else
                if (_data != nullptr)
                    ::munmap(_data, _size);
                if (_fd >= 0)
                    ::close(_fd);
                _fd = -1;
#endif
                _data = nullptr;
            }

#if defined(_WIN32)
            HANDLE _file    = INVALID_HANDLE_VALUE;
            HANDLE _mapping = nullptr;
#else
            int _fd = -1;
#endif
            unsigned char* _data = nullptr; // read only (PROT_READ); not const for munmap()
            std::size_t    _size = 0;
            Stamp          _stamp{};
        };

#if !defined(_WIN32)
        // Another program truncating the file while it is mapped makes reading
        // past the new end raise SIGBUS, which would kill the app. While a read
        // is in progress, a fault inside its mapping gets a zero page instead,
        // and the read reports that the file changed. Faults elsewhere go to
        // whatever handler was there before.
        class BusGuard
        {
          public:
            // data: a mapping's start (page-aligned, as mmap() returns it).
            BusGuard(unsigned char* data, std::size_t size)
            {
                const std::scoped_lock lock(mutex());
                for (std::size_t i = 0; i < kSlots; ++i)
                {
                    unsigned char* expected = nullptr;
                    if (slots()[i].begin.compare_exchange_strong(expected, data))
                    {
                        _slot              = i;
                        slots()[i].end     = data + size;
                        slots()[i].faulted = false;
                        break;
                    }
                }
                if (s_users.fetch_add(1) == 0) // the first guard installs the handler
                {
                    pageSize() = static_cast<std::uintptr_t>(::sysconf(_SC_PAGESIZE));
                    struct sigaction action{};
                    action.sa_sigaction = &BusGuard::onBus;
                    action.sa_flags     = SA_SIGINFO;
                    sigemptyset(&action.sa_mask);
                    ::sigaction(SIGBUS, &action, &previous());
                }
            }

            ~BusGuard()
            {
                const std::scoped_lock lock(mutex());
                if (_slot < kSlots)
                {
                    slots()[_slot].end   = nullptr;
                    slots()[_slot].begin = nullptr;
                }
                if (s_users.fetch_sub(1) == 1) // the last one restores the previous one
                    ::sigaction(SIGBUS, &previous(), nullptr);
            }

            BusGuard(const BusGuard&)            = delete;
            BusGuard& operator=(const BusGuard&) = delete;
            BusGuard(BusGuard&&)                 = delete;
            BusGuard& operator=(BusGuard&&)      = delete;

            [[nodiscard]] bool faulted() const noexcept
            {
                return _slot < kSlots && slots()[_slot].faulted;
            }

          private:
            static constexpr std::size_t kSlots = 16; // concurrent reads guarded

            struct Slot
            {
                std::atomic<unsigned char*> begin{nullptr};
                std::atomic<unsigned char*> end{nullptr};
                std::atomic<bool>           faulted{false};
            };

            static std::array<Slot, kSlots>& slots() noexcept
            {
                static std::array<Slot, kSlots> instance;
                return instance;
            }

            static std::mutex& mutex() noexcept
            {
                static std::mutex instance;
                return instance;
            }

            static inline std::atomic<std::size_t> s_users{0}; // guards alive (changed under mutex())

            static std::uintptr_t& pageSize() noexcept
            {
                static std::uintptr_t instance = 4096;
                return instance;
            }

            static struct sigaction& previous() noexcept
            {
                static struct sigaction instance{};
                return instance;
            }

            static void onBus(int signal, siginfo_t* info, void* context)
            {
                const auto* const address = static_cast<const unsigned char*>(info->si_addr);
                const std::less<> before;
                for (auto& slot : slots())
                {
                    unsigned char* const begin = slot.begin;
                    if (begin == nullptr || before(address, begin) || !before(address, slot.end.load()))
                        continue;
                    // Back the vanished page with zeros and let the read go on. The
                    // mapping starts on a page, so the faulting one is a whole number
                    // of pages past its start.
                    const auto offset = static_cast<std::uintptr_t>(address - begin);
                    void*      page   = begin + offset / pageSize() * pageSize();
                    if (::mmap(page, pageSize(), PROT_READ, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0) == MAP_FAILED)
                        break; // cannot: as if it were not ours
                    slot.faulted = true;
                    return;
                }
                const struct sigaction& old = previous();
                if ((static_cast<unsigned>(old.sa_flags) & static_cast<unsigned>(SA_SIGINFO)) != 0U && old.sa_sigaction != nullptr)
                    old.sa_sigaction(signal, info, context);
                else if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN && old.sa_handler != nullptr)
                    old.sa_handler(signal);
                else if (old.sa_handler != SIG_IGN)
                {
                    ::signal(SIGBUS, SIG_DFL);
                    ::raise(SIGBUS);
                }
            }

            std::size_t _slot = kSlots;
        };
#endif

        using Key = std::array<std::uint32_t, 3>; // a vertex's float coordinates, bit for bit

        std::uint64_t mix(std::uint64_t value) noexcept // splitmix64 finalizer
        {
            value ^= value >> 30U;
            value *= 0xbf58476d1ce4e5b9ULL;
            value ^= value >> 27U;
            value *= 0x94d049bb133111ebULL;
            return value ^ (value >> 31U);
        }

        std::uint64_t hashOf(const Key& key) noexcept
        {
            return mix((static_cast<std::uint64_t>(key[0]) << 32U | key[1]) ^ mix(key[2]));
        }

    } // namespace

    bool isBinarySTL(const std::filesystem::path& path)
    {
        std::error_code ec;
        const auto      size = std::filesystem::file_size(path, ec);
        if (ec || size < kHeaderSize + kFacetSize)
            return false;
        std::ifstream       file(path, std::ios::binary);
        std::array<char, 4> count{};
        if (!file.seekg(80).read(count.data(), count.size()))
            return false;
        std::uint32_t triangles = 0;
        std::memcpy(&triangles, count.data(), count.size());
        return size == kHeaderSize + kFacetSize * static_cast<std::uintmax_t>(triangles);
    }

    namespace
    {
        // Merges the corners of a mapped binary STL's facets into nodes, as
        // RWStl does, in phases spread with parallelFor (see readBinarySTL()).
        class CornerMerger
        {
          public:
            CornerMerger(const unsigned char* records, std::size_t triangles, const ParallelFor& parallelFor)
                : records_(records)
                , parallelFor_(&parallelFor)
                , triangles_(triangles)
                , corners_(triangles * 3)
                , buckets_(std::clamp<std::size_t>(corners_ / 2048, 1, std::size_t{1} << 14U))
                , chunks_{corners_, std::min<std::size_t>(256, std::max<std::size_t>(1, corners_ / 4096))}
            { }

            // 1. Scatters corners into hash buckets: equal vertices share a
            //    bucket. Each chunk counts, then writes, its corners at
            //    precomputed offsets.
            void scatter()
            {
                std::vector<std::uint32_t> counts(chunks_.parts * buckets_, 0);
                forChunks([&](std::size_t chunk, std::size_t c) { ++counts[chunk * buckets_ + hashOf(keyOf(c)) % buckets_]; });

                // Where each (chunk, bucket) starts writing: buckets in order,
                // and within a bucket, chunks in order. counts is chunk-major,
                // so the column sums and offsets are computed one bucket per call.
                bucketStart_.assign(buckets_ + 1, 0);
                std::vector<std::size_t> offsets(chunks_.parts * buckets_);
                run(0, buckets_, [&](std::size_t bucket) {
                    std::size_t total = 0;
                    for (std::size_t chunk = 0; chunk < chunks_.parts; ++chunk)
                        total += counts[chunk * buckets_ + bucket];
                    bucketStart_[bucket + 1] = total;
                });
                std::partial_sum(bucketStart_.begin(), bucketStart_.end(), bucketStart_.begin());
                run(0, buckets_, [&](std::size_t bucket) {
                    std::size_t position = bucketStart_[bucket];
                    for (std::size_t chunk = 0; chunk < chunks_.parts; ++chunk)
                    {
                        offsets[chunk * buckets_ + bucket] = position;
                        position += counts[chunk * buckets_ + bucket];
                    }
                });
                counts = {};
                // Not zero-filled: one thread zeroing 4 bytes per corner (Lucy:
                // 336 MB per array) was a large share of the import's
                // sequential time. Every entry is written here, by the workers.
                order_.resize(corners_);
                forChunks([&](std::size_t chunk, std::size_t c) {
                    order_[offsets[chunk * buckets_ + hashOf(keyOf(c)) % buckets_]++] = static_cast<std::uint32_t>(c);
                });
            }

            // 2. In each bucket, sorts by (vertex, corner): every corner points
            //    at the first corner (in file order) with the same vertex. Each
            //    bucket's keys (a few thousand) are copied next to their corner
            //    first, so the sort runs in cache: comparing straight from the
            //    mapped file cost two random reads per comparison, and was most
            //    of the import's time.
            void findFirsts()
            {
                first_.resize(corners_); // every corner is in one bucket
                run(0, buckets_, [&](std::size_t bucket) {
                    thread_local std::vector<std::pair<Key, std::uint32_t>> local;
                    local.clear();
                    for (std::size_t i = bucketStart_[bucket]; i < bucketStart_[bucket + 1]; ++i)
                        local.emplace_back(keyOf(order_[i]), order_[i]);
                    std::ranges::sort(local);
                    for (auto group = local.begin(); group != local.end();)
                    {
                        auto stop = group;
                        while (stop != local.end() && stop->first == group->first)
                            first_[(stop++)->second] = group->second;
                        group = stop;
                    }
                });
            }

            // 3. Numbers the nodes in order of first appearance (RWStl's
            //    order), then gives every corner its node (reusing order_).
            void numberNodes()
            {
                std::vector<std::uint32_t> firstsBefore(chunks_.parts + 1, 0);
                run(0, chunks_.parts, [&](std::size_t chunk) {
                    std::uint32_t count = 0;
                    for (std::size_t c = chunks_.begin(chunk); c < chunks_.begin(chunk + 1); ++c)
                        count += first_[c] == c ? 1U : 0U;
                    firstsBefore[chunk + 1] = count;
                });
                std::partial_sum(firstsBefore.begin(), firstsBefore.end(), firstsBefore.begin());
                nodes_ = firstsBefore.back();
                run(0, chunks_.parts, [&](std::size_t chunk) {
                    std::uint32_t node = firstsBefore[chunk];
                    for (std::size_t c = chunks_.begin(chunk); c < chunks_.begin(chunk + 1); ++c)
                        if (first_[c] == c)
                            order_[c] = ++node; // 1-based, as Poly_Triangulation
                });
                forChunks([&](std::size_t, std::size_t c) {
                    if (first_[c] != c)
                        order_[c] = order_[first_[c]];
                });
            }

            // 4. Keeps the triangles whose three nodes differ, in file order,
            //    in a triangulation storing its nodes as float or double. Null
            //    if no triangle is left.
            [[nodiscard]] occ::handle<Poly_Triangulation> build(bool doublePrecision) const
            {
                const Split                triangleChunks{triangles_, chunks_.parts};
                std::vector<std::uint32_t> keptBefore(triangleChunks.parts + 1, 0);
                run(0, triangleChunks.parts, [&](std::size_t chunk) {
                    std::uint32_t count = 0;
                    for (std::size_t t = triangleChunks.begin(chunk); t < triangleChunks.begin(chunk + 1); ++t)
                        count += kept(t) ? 1U : 0U;
                    keptBefore[chunk + 1] = count;
                });
                std::partial_sum(keptBefore.begin(), keptBefore.end(), keptBefore.begin());
                if (keptBefore.back() == 0)
                    return {};

                occ::handle<Poly_Triangulation> mesh = new Poly_Triangulation();
                mesh->SetDoublePrecision(doublePrecision); // STL stores floats: single loses nothing
                mesh->ResizeNodes(static_cast<int>(nodes_), false);
                mesh->ResizeTriangles(static_cast<int>(keptBefore.back()), false);
                forChunks([&](std::size_t, std::size_t c) {
                    if (first_[c] != c)
                        return;
                    const Key            key = keyOf(c);
                    std::array<float, 3> xyz{};
                    std::memcpy(xyz.data(), key.data(), sizeof(xyz));
                    mesh->SetNode(static_cast<int>(order_[c]),
                                  gp_Pnt(static_cast<double>(xyz[0]), static_cast<double>(xyz[1]), static_cast<double>(xyz[2])));
                });
                run(0, triangleChunks.parts, [&](std::size_t chunk) {
                    int index = static_cast<int>(keptBefore[chunk]);
                    for (std::size_t t = triangleChunks.begin(chunk); t < triangleChunks.begin(chunk + 1); ++t)
                        if (kept(t))
                            mesh->SetTriangle(++index, Poly_Triangle(static_cast<int>(order_[3 * t]), static_cast<int>(order_[3 * t + 1]),
                                                                     static_cast<int>(order_[3 * t + 2])));
                });
                return mesh;
            }

          private:
            void run(std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) const
            {
                runParallel(*parallelFor_, first, last, body);
            }

            // body(chunk, corner) for every corner, one chunk per parallelFor call.
            template <typename Body>
            void forChunks(const Body& body) const
            {
                run(0, chunks_.parts, [&](std::size_t chunk) {
                    for (std::size_t c = chunks_.begin(chunk); c < chunks_.begin(chunk + 1); ++c)
                        body(chunk, c);
                });
            }

            [[nodiscard]] Key keyOf(std::size_t corner) const
            {
                Key key;
                std::memcpy(key.data(), records_ + corner / 3 * kFacetSize + kNormalSize + corner % 3 * kVertexSize, kVertexSize);
                // -0.0 is the same point as 0.0: one vertex, so the mesh (and the
                // B-Rep built from it) has no seam there. RWStl keeps them apart.
                std::ranges::replace(key, 0x80000000U, 0U);
                return key;
            }

            // Whether triangle t's three nodes differ (once numberNodes() ran).
            [[nodiscard]] bool kept(std::size_t t) const
            {
                const std::uint32_t a = order_[3 * t];
                const std::uint32_t b = order_[3 * t + 1];
                const std::uint32_t c = order_[3 * t + 2];
                return a != b && b != c && a != c;
            }

            const unsigned char*               records_;
            const ParallelFor*                 parallelFor_;
            std::size_t                        triangles_;
            std::size_t                        corners_;
            std::size_t                        buckets_;
            Split                              chunks_;
            std::vector<std::size_t>           bucketStart_;
            UninitializedVector<std::uint32_t> order_; // corners by bucket, then each corner's node
            UninitializedVector<std::uint32_t> first_; // each corner's first corner with the same vertex
            std::size_t                        nodes_ = 0;
        };
    } // namespace

    occ::handle<Poly_Triangulation> readBinarySTL(const std::filesystem::path& path,
                                                  const Message_ProgressRange& progress,
                                                  const ParallelFor&           parallelFor,
                                                  bool                         doublePrecision)
    {
        const MappedFile file(path);
#if !defined(_WIN32)
        const BusGuard guard(file.mapping(), file.size());
#endif
        if (file.size() < kHeaderSize)
            throw std::runtime_error("Not a binary STL file: " + toUtf8(path));
        std::uint32_t declared = 0;
        std::memcpy(&declared, file.data() + 80, 4);
        if (file.size() != kHeaderSize + kFacetSize * static_cast<std::size_t>(declared))
            throw std::runtime_error("Truncated or malformed binary STL file: " + toUtf8(path));
        if (declared == 0)
            throw std::runtime_error("No triangle in STL file: " + toUtf8(path));
        // Poly_Triangulation counts nodes and triangles with int.
        if (static_cast<std::size_t>(declared) * 3 > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            throw std::runtime_error("STL file too large: " + toUtf8(path));

        Message_ProgressScope scope(progress, "Read binary STL", 4);
        const auto            step = [&] {
            if (scope.UserBreak())
                throw std::runtime_error("STL import cancelled: " + toUtf8(path));
            scope.Next();
        };
        CornerMerger merger(file.data() + kHeaderSize, declared, parallelFor);
        merger.scatter();
        step();
        merger.findFirsts();
        step();
        merger.numberNodes();
        step();
        occ::handle<Poly_Triangulation> mesh = merger.build(doublePrecision);
        if (mesh.IsNull())
            throw std::runtime_error("No triangle in STL file: " + toUtf8(path));
        if (scope.UserBreak())
            throw std::runtime_error("STL import cancelled: " + toUtf8(path));
#if !defined(_WIN32)
        const bool faulted = guard.faulted();
#else
        const bool faulted = false;
#endif
        if (faulted || file.changedSinceMapped())
            throw std::runtime_error("STL file changed while it was imported: " + toUtf8(path));
        scope.Next();
        return mesh;
    }
} // namespace geometry::occt
