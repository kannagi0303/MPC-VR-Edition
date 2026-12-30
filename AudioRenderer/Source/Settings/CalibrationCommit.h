#pragma once
#include "../Calibration/CalibrationMerge.h"
#include <ktmw32.h>
#pragma comment(lib,"KtmW32.lib")

namespace CalibrationPageSync {
    // Read committed settings even if the player is paused and has not
    // delivered a sample since the last Control Center transaction.
    inline bool read(Snapshot& result){
        for(int attempt=0;attempt<3;++attempt){
            Snapshot next;
            next.revision=CalibrationStore::revision();
            next.settings.playback=CalibrationStore::load();
            next.settings.stereoRoom=CalibrationStore::stereoRoom();
            next.settings.surround=CalibrationStore::surroundMode();
            next.enabled=CalibrationStore::enabled();
            if(next.revision==CalibrationStore::revision()){
                result=next;
                return true;
            }
        }
        return false;
    }

    // Use the same atomic publication boundary as CC. The revision check
    // belongs inside the transaction, after merge and any conflict prompt.
    inline HRESULT commit(const Snapshot& latest,Snapshot& next){
        HANDLE tx=CreateTransaction(nullptr,nullptr,0,0,0,0,nullptr);
        if(tx==INVALID_HANDLE_VALUE)return HRESULT_FROM_WIN32(GetLastError());
        HKEY key=nullptr;
        LSTATUS error=RegCreateKeyTransactedW(HKEY_CURRENT_USER,CalibrationStore::key,0,nullptr,0,
            KEY_QUERY_VALUE|KEY_SET_VALUE|KEY_WOW64_64KEY,nullptr,&key,nullptr,tx,nullptr);
        ULONGLONG stamp=0;
        if(error==ERROR_SUCCESS){
            DWORD bytes=sizeof(stamp),type=0;
            error=RegQueryValueExW(key,L"SettingsRevision",nullptr,&type,
                                   reinterpret_cast<BYTE*>(&stamp),&bytes);
            if(error==ERROR_FILE_NOT_FOUND)error=ERROR_SUCCESS;
            else if(error==ERROR_SUCCESS && (type!=REG_QWORD || bytes!=sizeof(stamp)))
                error=ERROR_INVALID_DATA;
            if(error==ERROR_SUCCESS && stamp!=latest.revision)error=ERROR_REVISION_MISMATCH;
        }
        const auto write=[&](const wchar_t* name,DWORD type,const auto& value){
            if(error==ERROR_SUCCESS)
                error=RegSetValueExW(key,name,0,type,reinterpret_cast<const BYTE*>(&value),sizeof(value));
        };
        const auto& data=next.settings;
        write(L"PlaybackV5",REG_BINARY,data.playback);
        if(data.surround!=latest.settings.surround)write(L"RearRelative",REG_DWORD,data.surround);
        if(data.stereoRoom!=latest.settings.stereoRoom)write(L"StereoRoom",REG_DWORD,data.stereoRoom);
        if(next.enabled!=latest.enabled)write(L"SpeakerCalibration",REG_DWORD,DWORD(next.enabled));
        FILETIME time{};
        GetSystemTimeAsFileTime(&time);
        stamp=(ULONGLONG(time.dwHighDateTime)<<32)|time.dwLowDateTime;
        if(stamp==latest.revision)++stamp;
        write(L"SettingsRevision",REG_QWORD,stamp);
        if(key)RegCloseKey(key);
        if(error==ERROR_SUCCESS && !CommitTransaction(tx))error=GetLastError();
        CloseHandle(tx);
        if(error==ERROR_SUCCESS)next.revision=stamp;
        return HRESULT_FROM_WIN32(error);
    }
}
