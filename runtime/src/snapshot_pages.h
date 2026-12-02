#ifndef VB_SNAPSHOT_PAGES_H
#define VB_SNAPSHOT_PAGES_H
/* Private guest-thread-owned immutable history pages. Public state files keep
 * their contiguous checked format. Sample fingerprints only select a bounded
 * candidate set: unqualified equality always compares every byte. Qualified
 * immutable source identities may reuse a page with the same nonreused token.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <memory>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include "retcomm_rbengine/snap_ring.h"

namespace vb_history {
using std::size_t;
constexpr size_t page_size=4096;
constexpr size_t rollback_budget=512u*1024u*1024u,rewind_budget=640u*1024u*1024u;
// Account allocator headers/alignment as well as requested storage. The fixed
// bootstrap allowance covers the budget/control block and owning C++ wrappers.
constexpr size_t allocation_overhead=64,workspace_allowance=32u*1024u;
class BudgetExceeded:public std::bad_alloc {
    const char* message;
public:
    explicit BudgetExceeded(const char* text):message(text){}
    const char* what() const noexcept override{return message;}
};
class MemoryBudget {
    size_t limit_bytes,owned_bytes=0,peak_bytes=0;
    const char* message;
public:
    explicit MemoryBudget(size_t limit,const char* text):limit_bytes(limit),message(text){acquire(4096);}
    void acquire(size_t n) {
        if(n>limit_bytes-owned_bytes)throw BudgetExceeded(message);
        owned_bytes+=n;peak_bytes=std::max(peak_bytes,owned_bytes);
    }
    void release(size_t n) noexcept{owned_bytes-=n;}
    size_t used() const{return owned_bytes;}
    size_t peak() const{return peak_bytes;}
};
using BudgetRef=std::shared_ptr<MemoryBudget>;
// A reservation covers bounded work not allocated through BudgetAllocator,
// including stack scratch and the opaque C ring's two fixed allocations.
class Reservation {
    BudgetRef memory;
    size_t bytes;
public:
    Reservation(BudgetRef budget,size_t n):memory(std::move(budget)),bytes(n){if(memory)memory->acquire(bytes);}
    ~Reservation(){if(memory)memory->release(bytes);}
    Reservation(const Reservation&)=delete;
    Reservation& operator=(const Reservation&)=delete;
};
template<class T> class BudgetAllocator {
    template<class> friend class BudgetAllocator;
    BudgetRef memory;
public:
    using value_type=T;
    using propagate_on_container_move_assignment=std::true_type;
    using propagate_on_container_swap=std::true_type;
    BudgetAllocator() noexcept=default;
    explicit BudgetAllocator(BudgetRef budget) noexcept:memory(std::move(budget)){}
    template<class U> BudgetAllocator(const BudgetAllocator<U>& other) noexcept:memory(other.memory){}
    T* allocate(size_t n) {
        if(n>(std::numeric_limits<size_t>::max()-allocation_overhead)/sizeof(T))throw std::bad_alloc();
        const size_t charge=n*sizeof(T)+allocation_overhead;
        if(memory)memory->acquire(charge);
        try{return std::allocator<T>{}.allocate(n);}
        catch(...){if(memory)memory->release(charge);throw;}
    }
    void deallocate(T* p,size_t n) noexcept {
        std::allocator<T>{}.deallocate(p,n);
        if(memory)memory->release(n*sizeof(T)+allocation_overhead);
    }
    BudgetRef budget() const noexcept{return memory;}
    template<class U> bool operator==(const BudgetAllocator<U>& other) const noexcept{return memory==other.memory;}
    template<class U> bool operator!=(const BudgetAllocator<U>& other) const noexcept{return !(*this==other);}
};
template<class T> struct BudgetDeleter {
    BudgetAllocator<T> allocator;
    void operator()(T* p) noexcept {
        if(p){std::allocator_traits<BudgetAllocator<T>>::destroy(allocator,p);allocator.deallocate(p,1);}
    }
};
template<class T,class... Args>
std::unique_ptr<T,BudgetDeleter<T>> make_owned(BudgetRef memory,Args&&... args) {
    BudgetAllocator<T> allocator(std::move(memory));
    T* value=allocator.allocate(1);
    try{std::allocator_traits<BudgetAllocator<T>>::construct(allocator,value,std::forward<Args>(args)...);}
    catch(...){allocator.deallocate(value,1);throw;}
    return std::unique_ptr<T,BudgetDeleter<T>>(value,BudgetDeleter<T>{allocator});
}
struct PageCosts {
    uint64_t live_pages=0,peak_pages=0,allocated_pages=0,copied_bytes=0,hits=0,comparison_span_bytes=0;
    uint64_t version_hits=0;
};
struct Page {
    std::shared_ptr<PageCosts> costs;
    size_t size;
    std::array<uint8_t,page_size> bytes;
    Page(std::shared_ptr<PageCosts> c,const uint8_t* data,size_t n):costs(std::move(c)),size(n) {
        std::memcpy(bytes.data(),data,n);
        ++costs->live_pages;++costs->allocated_pages;costs->copied_bytes+=n;
        costs->peak_pages=std::max(costs->peak_pages,costs->live_pages);
    }
    ~Page(){--costs->live_pages;}
};
using PageRef=std::shared_ptr<const Page>;
class PagePool {
    BudgetRef memory;
    struct Candidate {std::weak_ptr<const Page> page;unsigned hits=0;};
    using Bucket=std::vector<Candidate,BudgetAllocator<Candidate>>;
    using IndexValue=std::pair<const uint64_t,Bucket>;
    std::unordered_map<uint64_t,Bucket,std::hash<uint64_t>,std::equal_to<uint64_t>,BudgetAllocator<IndexValue>> index;
    std::shared_ptr<PageCosts> counters;
    size_t bucket_limit;
    struct Version {uint64_t token;std::weak_ptr<const Page> page;};
    struct AddressHash {
        size_t operator()(const void* p) const {
            uint64_t x=static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(p));
            x^=x>>33;x*=0xff51afd7ed558ccdull;x^=x>>33;
            return static_cast<size_t>(x);
        }
    };
    using VersionValue=std::pair<const void* const,Version>;
    std::unordered_map<const void*,Version,AddressHash,std::equal_to<const void*>,BudgetAllocator<VersionValue>> versions;
    static uint64_t word(const uint8_t* p){uint64_t v;std::memcpy(&v,p,8);return v;}
public:
    explicit PagePool(size_t limit=65536,BudgetRef budget={}):
        memory(budget?std::move(budget):std::make_shared<MemoryBudget>(std::numeric_limits<size_t>::max(),"History memory limit exceeded")),
        index(0,std::hash<uint64_t>{},std::equal_to<uint64_t>{},BudgetAllocator<IndexValue>(memory)),
        counters(std::allocate_shared<PageCosts>(BudgetAllocator<PageCosts>(memory))),
        bucket_limit(std::max(size_t(1),limit)),
        versions(0,AddressHash{},std::equal_to<const void*>{},BudgetAllocator<VersionValue>(memory)){}
    BudgetRef budget() const noexcept{return memory;}
    std::shared_ptr<const PageCosts> costs() const{return counters;}
    size_t indexed_buckets() const{return index.size();}
    size_t indexed_versions() const{return versions.size();}
    static uint64_t fingerprint(const uint8_t* p,size_t n) {
        uint64_t h=uint64_t(n)*0x9e3779b97f4a7c15ull;
        if(n>=8) {
            for(size_t offset:{size_t(0),(n-8)/3,(n-8)*2/3,n-8}) {
                h^=word(p+offset)+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2);
            }
        } else for(size_t i=0;i<n;++i)h=(h^p[i])*0x100000001b3ull;
        return h;
    }
    PageRef intern(const uint8_t* data,size_t n) {
        if(!n || n>page_size)throw std::invalid_argument("Invalid history page size");
        const uint64_t key=fingerprint(data,n);
        auto found=index.find(key);
        if(found!=index.end()) {
            auto& bucket=found->second;
            for(auto it=bucket.begin();it!=bucket.end();) {
                auto page=it->page.lock();
                if(!page){it=bucket.erase(it);continue;}
                counters->comparison_span_bytes+=n;
                if(page->size==n && !std::memcmp(page->bytes.data(),data,n)) {
                    it->hits=std::min(255u,it->hits+1);++counters->hits;return page;
                }
                ++it;
            }
        } else {
            // The lookup table owns no pages. Evicting a live weak entry only
            // loses a possible cache hit, never snapshot bytes or ownership.
            if(index.size()>=bucket_limit)index.erase(index.begin());
            found=index.emplace(key,Bucket{BudgetAllocator<Candidate>(memory)}).first;
        }
        // Separate Page/control allocations: make_shared would retain the
        // full 4KiB allocation until every cached weak reference expires.
        auto owner=make_owned<Page>(memory,counters,data,n);
        auto deleter=owner.get_deleter();
        PageRef page(owner.release(),deleter,BudgetAllocator<Page>(memory));
        auto& bucket=found->second;
        if(bucket.size()>=4) {
            auto victim=std::min_element(bucket.begin(),bucket.end(),
                [](const Candidate& a,const Candidate& b){return a.hits<b.hits;});
            *victim={page,0};
        } else bucket.push_back({page,0});
        return page;
    }
    // The caller owns this stable address and guarantees that a nonzero token
    // is never reused for changed bytes. Unknown/mutable sources use intern().
    PageRef intern_versioned(const uint8_t* data,size_t n,uint64_t token) {
        if(!token || n!=page_size)return intern(data,n);
        auto found=versions.find(data);
        if(found!=versions.end() && found->second.token==token) {
            auto page=found->second.page.lock();
            if(page && page->size==n){++counters->hits;++counters->version_hits;return page;}
        }
        auto page=intern(data,n);
        if(found==versions.end() && versions.size()>=bucket_limit)versions.erase(versions.begin());
        versions[data]={token,page};return page;
    }
};
struct Snapshot {
    struct Part {size_t offset;PageRef page;};
    std::vector<Part,BudgetAllocator<Part>> parts;
    size_t size=0;
    Snapshot()=default;
    explicit Snapshot(BudgetRef memory):parts(BudgetAllocator<Part>(std::move(memory))){}
    BudgetRef budget() const noexcept{return parts.get_allocator().budget();}
    bool read(size_t offset,void* destination,size_t count) const {
        if(offset>size || count>size-offset || (!destination && count))return false;
        if(!count)return true;
        auto it=std::upper_bound(parts.begin(),parts.end(),offset,
            [](size_t at,const Part& p){return at<p.offset;});
        if(it==parts.begin())return false;
        --it;auto* out=static_cast<uint8_t*>(destination);
        while(count) {
            if(it==parts.end() || offset<it->offset || offset-it->offset>=it->page->size)return false;
            const size_t local=offset-it->offset;
            const size_t n=std::min(count,it->page->size-local);
            std::memcpy(out,it->page->bytes.data()+local,n);
            out+=n;offset+=n;count-=n;++it;
        }
        return true;
    }
};
class Builder {
    PagePool& pool;
    Snapshot snapshot;
    std::array<uint8_t,page_size> pending;
    size_t used=0;
    void flush() {
        if(!used)return;
        snapshot.parts.push_back({snapshot.size,pool.intern(pending.data(),used)});
        snapshot.size+=used;used=0;
    }
public:
    explicit Builder(PagePool& p):pool(p),snapshot(p.budget()){}
    void append_versioned(const void* bytes,size_t n,uint64_t token) {
        if(n!=page_size || !token){append(bytes,n);return;}
        if(!bytes)throw std::invalid_argument("Null versioned history input");
        flush();snapshot.parts.push_back({snapshot.size,pool.intern_versioned(static_cast<const uint8_t*>(bytes),n,token)});
        snapshot.size+=n;
    }
    void append(const void* bytes,size_t n) {
        if(n && !bytes)throw std::invalid_argument("Null history input");
        const auto* in=static_cast<const uint8_t*>(bytes);
        // Large visited regions get natural page boundaries even when a
        // preceding scalar field or prior region has a short tail.
        if(n>=page_size)flush();
        while(n) {
            if(!used && n>=page_size) {
                snapshot.parts.push_back({snapshot.size,pool.intern(in,page_size)});
                snapshot.size+=page_size;in+=page_size;n-=page_size;continue;
            }
            const size_t take=std::min(n,page_size-used);
            std::memcpy(pending.data()+used,in,take);used+=take;in+=take;n-=take;
            if(used==page_size)flush();
        }
    }
    Snapshot finish(){flush();return std::move(snapshot);}
};
class Ring {
    BudgetRef memory;
    Reservation fixed_storage;
    struct Deleter {void operator()(RbeSnapRing* ring) const {rbe_snap_ring_destroy(ring);}};
    std::unique_ptr<RbeSnapRing,Deleter> ring;
    static unsigned checked_depth(unsigned n) {
        if(!n || n>512)throw std::invalid_argument("Invalid history depth");
        return n;
    }
    static void release(void* value) {
        auto* snapshot=static_cast<Snapshot*>(value);
        BudgetDeleter<Snapshot>{BudgetAllocator<Snapshot>(snapshot->budget())}(snapshot);
    }
    static int read(const void* value,size_t offset,void* destination,size_t count) {
        return static_cast<const Snapshot*>(value)->read(offset,destination,count);
    }
public:
    PagePool pool;
    explicit Ring(unsigned depth,size_t limit=rollback_budget,const char* message="Rollback history exceeds 512 MiB"):
        memory(std::make_shared<MemoryBudget>(limit,message)),
        // rbengine allocates one ring and one depth-element slot array, with
        // no allocation on object publication. Each slot contains one object,
        // a data pointer, two sizes and two uint32s; allow ample ABI padding
        // plus allocator overhead, and a spare slot in the ring structure.
        fixed_storage(memory,256+(checked_depth(depth)+1)*(sizeof(RbeSnapObject)+8*sizeof(size_t)+64)),
        ring(rbe_snap_ring_create(depth)),pool(65536,memory) {
        static_assert(sizeof(Ring)+sizeof(MemoryBudget)+256<4096,"History bootstrap allowance must cover its wrappers");
        if(!ring)throw std::bad_alloc();
    }
    const Snapshot* peek(uint32_t tick) const {
        const auto* object=rbe_snap_ring_peek_object(ring.get(),tick);
        return object?static_cast<const Snapshot*>(object->object):nullptr;
    }
    unsigned count() const {return rbe_snap_ring_count(ring.get());}
    void clear(){rbe_snap_ring_clear(ring.get());}
    void store(uint32_t tick,Snapshot snapshot) {
        if(!snapshot.size)throw std::invalid_argument("Empty history snapshot");
        if(snapshot.budget()!=memory)throw std::invalid_argument("History snapshot belongs to another budget");
        // Build the complete page handle before publishing. No byte flattening;
        // the shared provider owns only tick retention and handle destruction.
        auto owner=make_owned<Snapshot>(memory,std::move(snapshot));
        RbeSnapObject object{owner.get(),owner->size,release,read};
        if(!rbe_snap_ring_store_object(ring.get(),tick,&object))throw std::bad_alloc();
        owner.release();
    }
    void drop_after(uint32_t tick){rbe_snap_ring_drop_after(ring.get(),tick);}
    uint32_t oldest() const {return rbe_snap_ring_oldest_tick(ring.get());}
};
}
#endif
