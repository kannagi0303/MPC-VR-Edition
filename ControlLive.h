#pragma once
#include <windows.h>
#include <cmath>
#include <cstring>

// Local x64 mailbox. Sequence checks are single pass; no retries on playback threads.
// The two commit slots outlive previews so Apply followed by a drag cannot lose state.
namespace EditionControl {
struct Frame {
    DWORD mode, changed, sequence;
    double values[96];
};
struct Record {
    DWORD sequence, tick, mode, changed, magic, reserved, revisions[32];
    ULONGLONG values[96];
    LONG64 response;
};
static_assert(sizeof(Record)==928 && offsetof(Record,values)==152);
class Reader {
    HANDLE mapping_ = nullptr;
    volatile Record* records_ = nullptr;
    unsigned page_;
    DWORD seen_=0, saved_=0;
    bool active_=false;
    bool copy(const volatile Record& r,DWORD seq,Frame& f,bool commit) const noexcept {
        if(!seq || (seq&1))return false;
        MemoryBarrier();
        if(r.magic!=0x4D504302u)return false;
        Frame tmp{};
        tmp.sequence=seq;
        tmp.mode=r.mode;
        if(tmp.mode>2 || commit!=(tmp.mode==2))return false;
        tmp.changed=r.changed;
        if(commit){
            for(unsigned i=0;i<32;++i){
                const DWORD rev=r.revisions[i];
                if(rev && LONG(rev-saved_)>0)tmp.changed|=1u<<i;
            }
        }
        if(tmp.mode){
            // Audio appends calibration, its shared-bit marker and an optional
            // per-driver selection for high slots. The record size is unchanged.
            for(unsigned i=0;i<(page_?87u:25u);++i){
                const ULONGLONG bits=r.values[i];
                std::memcpy(&tmp.values[i],&bits,sizeof(bits));
                if(!std::isfinite(tmp.values[i]))return false;
            }
        }
        MemoryBarrier();
        if(r.sequence!=seq)return false;
        f=tmp;
        return true;
    }
public:
    explicit Reader(unsigned page,const wchar_t* name=L"Local\\MPCEdition.Live.v2") noexcept:page_(page){
        if(page>1)return;
        mapping_=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,DWORD(sizeof(Record)*4),name);
        if(mapping_){
            records_=static_cast<volatile Record*>(MapViewOfFile(mapping_,FILE_MAP_WRITE,0,0,sizeof(Record)*4));
            if(records_) saved_=records_[page+2].sequence & ~1u;
        }
    }
    Reader(const Reader&)=delete;
    Reader& operator=(const Reader&)=delete;
    ~Reader(){
        if(records_) UnmapViewOfFile(const_cast<const Record*>(records_));
        if(mapping_) CloseHandle(mapping_);
    }
    bool pollCommit(Frame& f) noexcept {
        if(!records_)return false;
        const auto& r=records_[page_+2];
        const DWORD seq=r.sequence;
        if(seq==saved_ || !copy(r,seq,f,true))return false;
        saved_=seq;
        active_=false;
        return true;
    }
    bool poll(Frame& f) noexcept {
        if(!records_)return false;
        if(pollCommit(f))return true;
        const auto& r=records_[page_];
        const DWORD seq=r.sequence;
        if(seq==seen_ && !active_)return false;
        if(!(seq&1) && seq!=seen_ && copy(r,seq,f,false)){
            if(f.mode==1 && GetTickCount()-r.tick<=3000u){
                seen_=seq;
                active_=true;
                return true;
            }
            seen_=seq;
            if(!active_)return false;
        }else if(!active_ || GetTickCount()-r.tick<=3000u)return false;
        active_=false;
        f=Frame{};
        f.sequence=seq;
        return true;
    }
    void ack(const Frame& f,unsigned status) noexcept {
        if(!records_ || !f.mode)return;
        auto& r=records_[page_+(f.mode==2?2:0)];
        if(r.sequence==f.sequence)
            InterlockedExchange64(&r.response,LONG64((ULONGLONG(f.sequence)<<32)|status));
    }
};
}
