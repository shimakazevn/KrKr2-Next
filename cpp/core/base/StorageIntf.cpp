//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// Universal Storage System
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include <algorithm>
#include <stdexcept>
#include <memory>
#include "StorageIntf.h"
#include "../visual/D3DTrace.h" // EffectLog.h
#include "../visual/PerfSwitch.h"
#include "StorageImpl.h"
#include "tjsUtils.h"
#include "MsgIntf.h"
#include "EventIntf.h"
#include "DebugIntf.h"
#include "tjsArray.h"
#include "SysInitIntf.h"
#include "XP3Archive.h"
#include "Xp3HnpLookup.h"
#include "TickCount.h"
#include "ncbind.hpp"

#define TVP_DEFAULT_ARCHIVE_CACHE_NUM 128
#define TVP_DEFAULT_AUTOPATH_CACHE_NUM 256
static const tjs_char *TVP_AUTOPATH_CACHE_MISS_MARKER = TJS_W("\x01");

//---------------------------------------------------------------------------
// global variables
//---------------------------------------------------------------------------
// current media ( ex. "http" "ftp" "file" )
ttstr TVPCurrentMedia = TJS_W("file");
// archive delimiter
// this changes '>' from '#' since 2.19 beta 14
tjs_char TVPArchiveDelimiter = '>';
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// statics
//---------------------------------------------------------------------------
static tTJSStaticCriticalSection TVPCreateStreamCS;
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// utilities
//---------------------------------------------------------------------------
ttstr TVPStringFromBMPUnicode(const tjs_uint16 *src, tjs_int maxlen) {
    // convert to ttstr from BMP unicode
    if(sizeof(tjs_char) == 2) {
        // sizeof(tjs_char) is 2 (windows native)
        if(maxlen == -1)
            return ttstr((const tjs_char *)src);
        else
            return ttstr((const tjs_char *)src, maxlen);
    } else if(sizeof(tjs_char) == 4) {
        // sizeof(tjs_char) is 4 (UCS32)
        // FIXME: NOT TESTED CODE
        tjs_int len = 0;
        const tjs_uint16 *p = src;
        while(*p)
            len++, p++;
        if(maxlen != -1 && len > maxlen)
            len = maxlen;
        ttstr ret((tTJSStringBufferLength)(len));
        tjs_char *dest = ret.Independ();
        p = src;
        while(len && *p) {
            *dest = *p;
            dest++;
            p++;
            len--;
        }
        *dest = 0;
        ret.FixLen();
        return ret;
    }
    return (const tjs_char *)TVPTjsCharMustBeTwoOrFour;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPStorageMediaManager
//---------------------------------------------------------------------------
class tTVPStorageMediaManager {
    class tMediaNameString : public tTJSString {
    public:
        bool operator==(const tMediaNameString &rhs) const {
            const tjs_char *l_p = c_str();
            const tjs_char *r_p = rhs.c_str();

            while(*l_p && *r_p) {
                if(*l_p == TJS_W(':'))
                    break;
                if(*r_p == TJS_W(':'))
                    break;
                if(*l_p != *r_p)
                    break;
                l_p++;
                r_p++;
            }
            if((*l_p == TJS_W(':') || *l_p == 0) &&
               (*r_p == TJS_W(':') || *r_p == 0))
                return true;
            return false;
        }
    };

    class tHashFunc {
    public:
        static tjs_uint32 Make(const tMediaNameString &key) {
            if(key.IsEmpty())
                return 0;
            const tjs_char *str = key.c_str();
            tjs_uint32 ret = 0;
            while(*str && *str != ':') {
                ret += *str;
                ret += (ret << 10);
                ret ^= (ret >> 6);
                str++;
            }
            ret += (ret << 3);
            ret ^= (ret >> 11);
            ret += (ret << 15);
            if(!ret)
                ret = (tjs_uint32)-1;
            return ret;
        }
    };

    class tMediaRecord {
    public:
        ttstr CurrentDomain;
        ttstr CurrentPath;
        tTJSRefHolder<iTVPStorageMedia> MediaIntf;
        tjs_int MediaNameLen;
        //		bool IsCaseSensitive;

        tMediaRecord(iTVPStorageMedia *media) :
            MediaIntf(media), CurrentDomain("."), CurrentPath("/") {
            ttstr name;
            media->GetName(name);
            MediaNameLen = name.GetLen();
        /*IsCaseSensitive = media->IsCaseSensitive();*/ }

        const tjs_char *GetDomainAndPath(const ttstr &name) const {
            return name.c_str() + MediaNameLen + 3;
            // 3 = strlen("://")
        }
    };

    typedef tTJSHashTable<tMediaNameString, tMediaRecord, tHashFunc, 16>
        tHashTable;

    tHashTable HashTable;

public:
    tTVPStorageMediaManager();

    ~tTVPStorageMediaManager();

private:
    static void ThrowUnsupportedMediaType(const ttstr &name);

    tMediaRecord *GetMediaRecord(const ttstr &name);

public:
    void Register(iTVPStorageMedia *media);

    void Unregister(iTVPStorageMedia *media);

    ttstr NormalizeStorageName(const ttstr &name, ttstr *ret_media = nullptr,
                               ttstr *ret_domain = nullptr,
                               ttstr *ret_path = nullptr);

    void SetCurrentDirectory(const ttstr &name);

    static ttstr ExtractMediaName(const ttstr &name);

    bool CheckExistentStorage(const ttstr &name);

    tTJSBinaryStream *Open(const ttstr &name, tjs_uint32 flags);

    void GetListAt(const ttstr &name, iTVPStorageLister *lister);

    ttstr GetLocallyAccessibleName(const ttstr &name);
} TVPStorageMediaManager;

//---------------------------------------------------------------------------
tTVPStorageMediaManager::tTVPStorageMediaManager() {
    iTVPStorageMedia *filemedia = TVPCreateFileMedia();
    Register(filemedia);
    filemedia->Release();
}

//---------------------------------------------------------------------------
tTVPStorageMediaManager::~tTVPStorageMediaManager() {}

//---------------------------------------------------------------------------
void tTVPStorageMediaManager::ThrowUnsupportedMediaType(const ttstr &name) {
    TVPThrowExceptionMessage(TVPUnsupportedMediaName, ExtractMediaName(name));
}

//---------------------------------------------------------------------------
tTVPStorageMediaManager::tMediaRecord *
tTVPStorageMediaManager::GetMediaRecord(const ttstr &name) {
    tMediaRecord *rec = HashTable.Find(*(tMediaNameString *)&name);
    if(!rec)
        ThrowUnsupportedMediaType(name);
    return rec;
}

//---------------------------------------------------------------------------
void tTVPStorageMediaManager::Register(iTVPStorageMedia *media) {
    ttstr medianame;
    media->GetName(medianame);

    tMediaRecord *rec = HashTable.Find(*(tMediaNameString *)&medianame);
    if(rec) return;

    tMediaRecord new_rec(media);

    HashTable.Add(*(tMediaNameString *)&medianame, new_rec);
}

//---------------------------------------------------------------------------
void tTVPStorageMediaManager::Unregister(iTVPStorageMedia *media) {
    ttstr medianame;
    media->GetName(medianame);

    tMediaRecord *rec = HashTable.Find(*(tMediaNameString *)&medianame);
    if(!rec)
        TVPThrowExceptionMessage(TVPMediaNameIsNotRegistered, medianame);
    HashTable.Delete(*(tMediaNameString *)&medianame);
}

//---------------------------------------------------------------------------
ttstr tTVPStorageMediaManager::NormalizeStorageName(const ttstr &name,
                                                    ttstr *ret_media,
                                                    ttstr *ret_domain,
                                                    ttstr *ret_path) {
    // Normalize storage name.

    // storage name is basically in following form:
    // media://domain/path

    // media is sort of access method, like "file", "http" ...etc.
    // domain represents in which computer the data is.
    // path is where the data is in the computer.

    // empty check
    if(name.IsEmpty())
        return name; // empty name is empty name

    // pre-normalize
    const tjs_char *pca; //, *pcb, *pcc;
    tjs_char *pa, *pb, *pc;

    ttstr tmp(name);
    TVPPreNormalizeStorageName(tmp);

    // unify path delimiter
    pa = tmp.Independ();
    while(*pa) {
        if(*pa == TJS_W('\\'))
            *pa = TJS_W('/');
        pa++;
    }

    // save in-archive storage name and normalize it
    ttstr inarchive_name;
    bool inarc_name_found = false;
    pca = tmp.c_str();
    pa = TJS_strchr(pca, TVPArchiveDelimiter);
    if(pa) {
        inarchive_name = ttstr(pa + 1);
        tTVPArchive::NormalizeInArchiveStorageName(inarchive_name);
        inarc_name_found = true;
        tmp = ttstr(pca, (int)(pa - pca));
    }
    if(tmp.IsEmpty())
        TVPThrowExceptionMessage(TVPInvalidPathName, name);

    // split the name into media, domain, path
    // (and guess what component is omitted)
    ttstr media, domain, path;

    // - find media name
    //   media name is: /^[A-Za-z]+:/
    pa = pb = tmp.Independ();
    while(*pa) {
#ifdef WIN32
        if(*pa == TJS_W(':'))
            break;
#else
        if(!((*pa >= TJS_W('A') && *pa <= TJS_W('Z')) ||
             (*pa >= TJS_W('a') && *pa <= TJS_W('z'))))
            break;
#endif
        pa++;
    }

    if(*pa == TJS_W(':')) {
        // media name found
        media = ttstr(pb, (int)(pa - pb));
        pa++;
    } else {
        pa = pb;
    }

    // - find domain name
    // at this place, pa may point one of following:
    //  ///path        (domain is omitted)
    //  //domain/path  (none is omitted)
    //  /path          (domain is omitted)
    //  relative-path  (domain and current path are omitted)

    if(pa[0] == TJS_W('/')) {
        if(pa[1] == TJS_W('/')) {
            if(pa[2] == TJS_W('/')) {
                // slash count 3: domain is ommited
                pa += 2;
            } else {
                // slash count 2: none is omitted
                pa += 2;
                // find '/' as a domain delimiter
                pc = TJS_strchr(pa, TJS_W('/'));
                if(!pc)
                    TVPThrowExceptionMessage(TVPInvalidPathName, name);
                domain = ttstr(pa, (int)(pc - pa));
                pa = pc;
            }
        } else {
            // slash count 1: domain is omitted
            ;
            //
        }
    }

    // - get path name
    path = pa;

    // supply omitted and normalize
    if(media.IsEmpty()) {
        media = TVPCurrentMedia;
        if(media.IsEmpty()) media = TJS_W("file");
    } else {
        // normalize media name ( make them all small )
        //        tjs_char *p = media.Independ();
        //        while(*p) {
        //            if(*p >= TJS_W('A') && *p <= TJS_W('Z'))
        //                *p += (TJS_W('a') - TJS_W('A'));
        //            p++;
        //        }
    }

    tMediaRecord *mediarec = GetMediaRecord(media);

    if(domain.IsEmpty())
        domain = mediarec->CurrentDomain;
    mediarec->MediaIntf.GetObjectNoAddRef()->NormalizeDomainName(domain);

    if(path.IsEmpty()) {
        path = TJS_W("/");
    } else if(path.c_str()[0] != TJS_W('/')) {
        path = mediarec->CurrentPath + path;
    }
    mediarec->MediaIntf.GetObjectNoAddRef()->NormalizePathName(path);

    // compress redudant path accesses
    if(inarc_name_found) {
        tjs_char tmp[2];
        tmp[0] = TVPArchiveDelimiter;
        tmp[1] = 0;
        path += tmp + inarchive_name;
    }

    pa = pb = pc = path.Independ(); // pa = read pointer, pb = write
                                    // pointer, pc = start
    tjs_int dot_count = -1;

    while(true) {
        if(*pa == TVPArchiveDelimiter || *pa == TJS_W('/') || *pa == 0) {
            tjs_char delim = 0;

            if(*pa && dot_count == 0) {
                // duplicated slashes
                pb--;
            } else if(dot_count > 0) {
                pb--;
                while(pb >= pc) {
                    if(*pb == TJS_W('/') || *pb == TVPArchiveDelimiter) {
                        dot_count--;
                        if(dot_count == 0) {
                            delim = *pb;
                            break;
                        }
                        if(*pb == TVPArchiveDelimiter)
                            TVPThrowExceptionMessage(TVPInvalidPathName, name);
                    }
                    pb--;
                }
                if(pb < pc)
                    TVPThrowExceptionMessage(TVPInvalidPathName, name);
            }

            if(!delim)
                *pb = *pa;
            else
                *pb = delim;
            if(*pa == 0)
                break;
            pb++;
            pa++;
            dot_count = 0;
        } else if(*pa == TJS_W('.')) {
            *(pb++) = *(pa++);
            if(dot_count != -1)
                dot_count++;
        } else {
            *(pb++) = *(pa++);
            dot_count = -1;
        }
    }

    path.FixLen();

    // merge and return normalize storage name
    if(ret_media)
        *ret_media = media;
    if(ret_domain)
        *ret_domain = domain;
    if(ret_path)
        *ret_path = path;

    tmp = media + TJS_W("://") + domain + path;

    return tmp;
}

//---------------------------------------------------------------------------
void tTVPStorageMediaManager::SetCurrentDirectory(const ttstr &name) {
    tjs_char ch = name.GetLastChar();
    if(ch != TJS_W('/') && ch != TJS_W('\\') && ch != TVPArchiveDelimiter)
        TVPThrowExceptionMessage(TVPMissingPathDelimiterAtLast);

    ttstr media, domain, path;
    NormalizeStorageName(name, &media, &domain, &path);

    tMediaRecord *rec = GetMediaRecord(media);
    rec->CurrentDomain = domain;
    rec->CurrentPath = path;
    TVPCurrentMedia = media;
}

//---------------------------------------------------------------------------
ttstr tTVPStorageMediaManager::ExtractMediaName(const ttstr &name) {
    // extract media name from normalized storage named "name".
    // returned media name does not contain colon.

    const tjs_char *p = name.c_str();
    const tjs_char *po = p;
    while(*p && *p != TJS_W(':'))
        p++;
    return { po, (size_t)(p - po) };
}

//---------------------------------------------------------------------------
bool tTVPStorageMediaManager::CheckExistentStorage(const ttstr &name) {
    // gateway for CheckExistentStorage
    // name must not be an in-archive storage name
    tMediaRecord *rec = GetMediaRecord(name);
    return rec->MediaIntf.GetObjectNoAddRef()->CheckExistentStorage(
        rec->GetDomainAndPath(name));
}

//---------------------------------------------------------------------------
tTJSBinaryStream *tTVPStorageMediaManager::Open(const ttstr &name,
                                                tjs_uint32 flags) {
    // gateway for Open
    // name must not be an in-archive storage name
    tMediaRecord *rec = GetMediaRecord(name);
    return rec->MediaIntf.GetObjectNoAddRef()->Open(rec->GetDomainAndPath(name),
                                                    flags);
}

//---------------------------------------------------------------------------
void tTVPStorageMediaManager::GetListAt(const ttstr &name,
                                        iTVPStorageLister *lister) {
    // gateway for GetListAt
    // name must not be an in-archive storage name
    tMediaRecord *rec = GetMediaRecord(name);
    /*return */ rec->MediaIntf.GetObjectNoAddRef()->GetListAt(
        rec->GetDomainAndPath(name), lister);
}

//---------------------------------------------------------------------------
ttstr tTVPStorageMediaManager::GetLocallyAccessibleName(const ttstr &name) {
    // gateway for GetLocallyAccessibleName
    // name must not be an in-archive storage name
    tMediaRecord *rec = GetMediaRecord(name);
    ttstr dname = rec->GetDomainAndPath(name);
    rec->MediaIntf.GetObjectNoAddRef()->GetLocallyAccessibleName(dname);
    return dname;
}

//---------------------------------------------------------------------------
void TVPGetListAt(const ttstr &name, iTVPStorageLister *lister) {
    TVPStorageMediaManager.GetListAt(name, lister);
}

//---------------------------------------------------------------------------
void TVPRegisterStorageMedia(iTVPStorageMedia *media) {
    TVPStorageMediaManager.Register(media);
}

//---------------------------------------------------------------------------
void TVPUnregisterStorageMedia(iTVPStorageMedia *media) {
    TVPStorageMediaManager.Unregister(media);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPNormalizeStorgeName : storage name normalization
//---------------------------------------------------------------------------
ttstr TVPNormalizeStorageName(const ttstr &_name)
// TODO: check what is done in TVPNormalizeStorageName
{
    return TVPStorageMediaManager.NormalizeStorageName(_name);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPSetCurrentDirectory
//---------------------------------------------------------------------------
void TVPSetCurrentDirectory(const ttstr &_name) {
    TVPStorageMediaManager.SetCurrentDirectory(_name);
    TVPClearStorageCaches();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPGetLocalName and TVPGetLocallyAccessibleName
//---------------------------------------------------------------------------
void TVPGetLocalName(ttstr &name) {
    ttstr tmp = TVPGetLocallyAccessibleName(name);
    if(tmp.IsEmpty())
        TVPThrowExceptionMessage(TVPCannotGetLocalName, name);
    name = tmp;
}

//---------------------------------------------------------------------------
ttstr TVPGetLocallyAccessibleName(const ttstr &name) {
    if(TJS_strchr(name.c_str(), TVPArchiveDelimiter))
        return TJS_W("");
    // in-archive storage is always not accessible from local file
    // system
    return TVPStorageMediaManager.GetLocallyAccessibleName(name);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPArchive
//---------------------------------------------------------------------------
void tTVPArchive::NormalizeInArchiveStorageName(ttstr &name) {
    // normalization of in-archive storage name does :
    if(name.IsEmpty())
        return;

    // make all characters small
    // change '\\' to '/'
    tjs_char *ptr = name.Independ();
    while(*ptr) {
        if(*ptr >= TJS_W('A') && *ptr <= TJS_W('Z'))
            *ptr += TJS_W('a') - TJS_W('A');
        else if(*ptr == TJS_W('\\'))
            *ptr = TJS_W('/');
        ptr++;
    }

    // eliminate duplicated slashes
    ptr = name.Independ();
    tjs_char *org_ptr = ptr;
    tjs_char *dest = ptr;
    while(*ptr) {
        if(*ptr != TJS_W('/')) {
            *dest = *ptr;
            ptr++;
            dest++;
        } else {
            if(ptr != org_ptr) {
                *dest = *ptr;
                ptr++;
                dest++;
            }
            while(*ptr == TJS_W('/'))
                ptr++;
        }
    }
    *dest = 0;

    name.FixLen();
}

//---------------------------------------------------------------------------
void tTVPArchive::AddToHash() {
    // enter all names to the hash table
    tjs_uint Count = GetCount();
    tjs_uint i;
    Hash.reserve(Count);
    HasHashedEntries = false;
    for(i = 0; i < Count; i++) {
        ttstr name = GetName(i);
        NormalizeInArchiveStorageName(name);
        if(!HasHashedEntries && xp3hnp::IsHashedEntryPath(name)) {
            HasHashedEntries = true;
        }
        Hash[name] = i;
    }
}

//---------------------------------------------------------------------------
bool tTVPArchive::HasHnpEntries() {
    if(!Init) {
        Init = true;
        AddToHash();
    }
    return HasHashedEntries;
}

//---------------------------------------------------------------------------
bool tTVPArchive::FindWithHnpFallback(const ttstr &name, tjs_uint &out_idx) {
    if(!HasHashedEntries) return false;
    ttstr dir, leaf;
    xp3hnp::SplitDirAndFile(name, dir, leaf);
    if(leaf.IsEmpty()) return false;
    const ttstr fhash = xp3hnp::FileHashHexLower(leaf);

    // 1. Plaintext dir + hashed leaf (e.g. image/sys/<64hex>)
    auto p = Hash.find(dir + fhash);
    if(p != Hash.end()) { out_idx = p->second; return true; }

    // 2. Hashed dir + hashed leaf (e.g. <16hex>/<64hex>)
    if(!dir.IsEmpty()) {
        const ttstr dhash = xp3hnp::PathHashHexLower(dir);
        p = Hash.find(dhash + TJS_W("/") + fhash);
        if(p != Hash.end()) { out_idx = p->second; return true; }
        p = Hash.find(dhash + TJS_W("/") + leaf);
        if(p != Hash.end()) { out_idx = p->second; return true; }
    }
    return false;
}

//---------------------------------------------------------------------------
tTJSBinaryStream *tTVPArchive::CreateStream(const ttstr &name) {
    if(name.IsEmpty())
        return nullptr;

    if(!Init) {
        Init = true;
        AddToHash();
    }

    const auto p = Hash.find(name);
    if(p != Hash.end())
        return CreateStreamByIndex(p->second);

    tjs_uint hnp_idx = 0;
    if(FindWithHnpFallback(name, hnp_idx))
        return CreateStreamByIndex(hnp_idx);

    TVPThrowExceptionMessage(TVPStorageInArchiveNotFound, name,
                             ArchiveName);
    return nullptr;
}

//---------------------------------------------------------------------------
bool tTVPArchive::IsExistent(const ttstr &name) {
    if(name.IsEmpty())
        return false;

    if(!Init) {
        Init = true;
        AddToHash();
    }

    if(Hash.find(name) != Hash.end())
        return true;

    tjs_uint hnp_idx = 0;
    return FindWithHnpFallback(name, hnp_idx);
}

//---------------------------------------------------------------------------
tjs_int tTVPArchive::GetFirstIndexStartsWith(const ttstr &prefix) {
    // returns first index which have 'prefix' at start of the name.
    // returns -1 if the target is not found.
    // the item must be sorted by ttstr::operator < , otherwise this
    // function will not work propertly.
    tjs_uint total_count = GetCount();
    tjs_int s = 0, e = total_count;
    while(e - s > 1) {
        tjs_int m = (e + s) / 2;
        if(!(GetName(m) < prefix)) {
            // m is after or at the target
            e = m;
        } else {
            // m is before the target
            s = m;
        }
    }

    // at this point, s or s+1 should point the target.
    // be certain.
    if(s >= (tjs_int)total_count)
        return -1; // out of the index
    if(GetName(s).StartsWith(prefix))
        return s;
    s++;
    if(s >= (tjs_int)total_count)
        return -1; // out of the index
    if(GetName(s).StartsWith(prefix))
        return s;
    return -1;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPArchiveCache
//---------------------------------------------------------------------------
class tTVPArchiveCache {
    typedef tTJSRefHolder<tTVPArchive> tHolder;
    tTJSHashCache<ttstr, tHolder> ArchiveCache;
    tTJSCriticalSection CS;

public:
    tTVPArchiveCache() : ArchiveCache(TVP_DEFAULT_ARCHIVE_CACHE_NUM) {}

    ~tTVPArchiveCache() = default;

    void SetMaxCount(tjs_int maxcount) {
        if(maxcount < 1)
            maxcount = 1;
        tTJSCSH csh(CS);
        ArchiveCache.SetMaxCount(maxcount);
    }

    void Clear() {
        // releases all elements
        tTJSCSH csh(CS);
        ArchiveCache.Clear();
    }

    tjs_uint GetCount() {
        tTJSCSH csh(CS);
        return ArchiveCache.GetCount();
    }

    tjs_uint GetMaxCount() {
        tTJSCSH csh(CS);
        return ArchiveCache.GetMaxCount();
    }

    tTVPArchive *Get(ttstr name) {
        name = TVPNormalizeStorageName(name);
        tTJSCSH csh(CS);
        tjs_uint32 hash = tTJSHashCache<ttstr, tHolder>::MakeHash(name);
        tHolder *ptr = ArchiveCache.FindAndTouchWithHash(name, hash);
        if(ptr) {
            return ptr->GetObject();
        }

        TVPAddLog(ttstr(TJS_W("(info) ArchiveCache miss: ")) + name);

        if(!TVPIsExistentStorageNoSearch(name)) {
            TVPThrowExceptionMessage(TVPCannotFindStorage, name);
        }

        tTVPArchive *arc = TVPOpenArchive(name, true);
        if(!arc) {
            TVPThrowExceptionMessage(TVPCannotFindStorage, name);
        }
        tHolder holder(arc);
        ArchiveCache.AddWithHash(name, hash, holder);
        return arc;
    }

private:
} TVPArchiveCache;

void TVPClearArchiveCache() { TVPArchiveCache.Clear(); }
tTVPArchive *TVPGetCachedArchive(const ttstr &name) {
    return TVPArchiveCache.Get(name);
}
tjs_uint TVPGetArchiveCacheCount() { return TVPArchiveCache.GetCount(); }
tjs_uint TVPGetArchiveCacheLimit() { return TVPArchiveCache.GetMaxCount(); }
void TVPSetArchiveCacheCount(tjs_uint max_count) {
    TVPArchiveCache.SetMaxCount((tjs_int)max_count);
}

static tTVPAtExit TVPClearArchiveCacheAtExit(TVP_ATEXIT_PRI_SHUTDOWN,
                                             TVPClearArchiveCache);
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPIsExistentStorageNoSearch
//---------------------------------------------------------------------------
bool TVPIsExistentStorageNoSearchNoNormalize(const ttstr &name) {
    // does name contain > ?
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    const tjs_char *sharp_pos = TJS_strchr(name.c_str(), TVPArchiveDelimiter);
    if(sharp_pos) {
        // this storagename indicates a file in an archive

        ttstr arcname(name, (int)(sharp_pos - name.c_str()));

        tTVPArchive *arc;
        arc = TVPArchiveCache.Get(arcname);
        bool ret;
        try {
            ttstr in_arc_name(sharp_pos + 1);
            tTVPArchive::NormalizeInArchiveStorageName(in_arc_name);
            ret = arc->IsExistent(in_arc_name);
        } catch(...) {
            arc->Release();
            throw;
        }
        arc->Release();
        return ret;
    }

    return TVPStorageMediaManager.CheckExistentStorage(name);
}

//---------------------------------------------------------------------------
bool TVPIsExistentStorageNoSearch(const ttstr &_name) {
    return TVPIsExistentStorageNoSearchNoNormalize(
        TVPNormalizeStorageName(_name));
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPExtractStorageExt
//---------------------------------------------------------------------------
ttstr TVPExtractStorageExt(const ttstr &name) {
    // extract an extension from name.
    // returned string will contain extension delimiter ( '.' ),
    // except for missing extension of the input string. ( returns
    // nullptr string when input string does not have an extension )

    const tjs_char *s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char *p = s + slen;
    p--;
    while(p >= s) {
        if(*p == TJS_W('\\'))
            break;
        if(*p == TJS_W('/'))
            break;
        if(*p == TVPArchiveDelimiter)
            break;
        if(*p == TJS_W('.')) {
            // found extension delimiter
            size_t extlen = (slen - (p - s));
            return { p, extlen };
        }

        p--;
    }

    // not found
    return {};
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPExtractStorageName
//---------------------------------------------------------------------------
ttstr TVPExtractStorageName(const ttstr &name) {
    // extract "name"'s storage name ( excluding path ) and return it.
    const tjs_char *s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char *p = s + slen;
    p--;
    while(p >= s) {
        if(*p == TJS_W('\\'))
            break;
        if(*p == TJS_W('/'))
            break;
        if(*p == TVPArchiveDelimiter)
            break;

        p--;
    }

    p++;
    if(p == s)
        return name;
    else
        return { p, (size_t)(slen - (p - s)) };
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPExtractStoragePath
//---------------------------------------------------------------------------
ttstr TVPExtractStoragePath(const ttstr &name) {
    // extract "name"'s path ( including last delimiter ) and return
    // it.
    const tjs_char *s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char *p = s + slen;
    p--;
    while(p >= s) {
        if(*p == TJS_W('\\'))
            break;
        if(*p == TJS_W('/'))
            break;
        if(*p == TVPArchiveDelimiter)
            break;

        p--;
    }

    p++;
    return { s, (size_t)(p - s) };
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPChopStorageExt
//---------------------------------------------------------------------------
extern ttstr TVPChopStorageExt(const ttstr &name) {
    // chop storage's extension and return it.
    const tjs_char *s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char *p = s + slen;
    p--;
    while(p >= s) {
        if(*p == TJS_W('\\'))
            break;
        if(*p == TJS_W('/'))
            break;
        if(*p == TVPArchiveDelimiter)
            break;
        if(*p == TJS_W('.')) {
            // found extension delimiter
            return { s, (size_t)(p - s) };
        }

        p--;
    }

    // not found
    return name;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// Auto search path support
//---------------------------------------------------------------------------
#define TVP_AUTO_PATH_HASH_SIZE 1024
std::vector<ttstr> TVPAutoPathList;
tTJSHashCache<ttstr, ttstr> TVPAutoPathCache(TVP_DEFAULT_AUTOPATH_CACHE_NUM);
// Every file of every archive is in here, so the table has to grow with them:
// with a fixed number of buckets each lookup compared hundreds of names.
struct tTVPAutoPathTable {
    struct tNameHash {
        size_t operator()(const ttstr &name) const {
            return tTJSHashFunc<ttstr>::Make(name);
        }
    };
    std::unordered_map<ttstr, ttstr, tNameHash> Map;

    ttstr *Find(const ttstr &name) {
        const auto it = Map.find(name);
        return it == Map.end() ? nullptr : &it->second;
    }
    void Add(const ttstr &name, const ttstr &path) { Map[name] = path; }
    void Clear() { Map.clear(); }
    size_t GetCount() const { return Map.size(); }
};
static tTVPAutoPathTable TVPAutoPathTable;
bool AutoPathTableInit = false;
// Patches that lie over everything (environ/PatchLayers.h), whatever a script adds later: by the name of the file, and those of the user and the
// published one also by their whole path, before the folder of the game itself.
static tTVPAutoPathTable TVPOverlayTable, TVPOverlayPaths;

//---------------------------------------------------------------------------
static void TVPInvalidateAutoPathTable() {
    TVPAutoPathTable.Clear();
    AutoPathTableInit = false;
}

//---------------------------------------------------------------------------
static void TVPClearAutoPathSearchCache() { TVPAutoPathCache.Clear(); }

//---------------------------------------------------------------------------
static void TVPClearAutoPathCache() {
    TVPAutoPathCache.Clear();
    TVPInvalidateAutoPathTable();
}

//---------------------------------------------------------------------------
struct tTVPClearAutoPathCacheCallback : public tTVPCompactEventCallbackIntf {
    void OnCompact(tjs_int level) override {
        if(level >= TVP_COMPACT_LEVEL_DEACTIVATE) {
            tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
            TVPClearAutoPathSearchCache();
        }
    }
} static TVPClearAutoPathCacheCallback;

static bool TVPClearAutoPathCacheCallbackInit = false;

//---------------------------------------------------------------------------
static tjs_uint TVPIndexAutoPathIntoTable(const ttstr &path, tTVPAutoPathTable &table = TVPAutoPathTable);

//---------------------------------------------------------------------------
void TVPAddAutoPath(const ttstr &name) {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    tjs_char lastchar = name.GetLastChar();
    if(lastchar != TVPArchiveDelimiter && lastchar != TJS_W('/') &&
       lastchar != TJS_W('\\'))
        TVPThrowExceptionMessage(TVPMissingPathDelimiterAtLast);

    ttstr normalized = TVPNormalizeStorageName(name);

    auto i =
        std::find(TVPAutoPathList.begin(), TVPAutoPathList.end(), normalized);
    if(i == TVPAutoPathList.end()) {
        TVPAutoPathList.push_back(normalized);

        // Fast AutoPath Indexing: merge only the newly added path into
        // the existing table instead of invalidating it. Games mount
        // their patch archives one by one at startup; a full table
        // rebuild per mount wastes a lot of time on large games.
        // Later additions overwrite same-name entries in the table,
        // which keeps the "last mounted wins" priority intact.
        if(AutoPathTableInit)
            TVPIndexAutoPathIntoTable(normalized);
    }

    // invalidate only the filename->path search cache, keep the table
    TVPAutoPathCache.Clear();
}

//---------------------------------------------------------------------------
void TVPRemoveAutoPath(const ttstr &name) {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    tjs_char lastchar = name.GetLastChar();
    if(lastchar != TVPArchiveDelimiter && lastchar != TJS_W('/') &&
       lastchar != TJS_W('\\'))
        TVPThrowExceptionMessage(TVPMissingPathDelimiterAtLast);

    ttstr normalized = TVPNormalizeStorageName(name);

    auto i =
        std::find(TVPAutoPathList.begin(), TVPAutoPathList.end(), normalized);
    if(i != TVPAutoPathList.end())
        TVPAutoPathList.erase(i);

    TVPClearAutoPathCache();
}

//---------------------------------------------------------------------------
static void TVPAddAutoPathRecursive(const ttstr &name, int depth) {
    // register the given folder and all its sub folders as auto paths
    // (krkrz compatibility; the game's Initialize.tjs probes for this
    // member and prints a notice when the engine lacks it)
    if(depth > 32)
        return; // guard against symlink loops

    ttstr folder = TVPNormalizeStorageName(name);
    if(folder.IsEmpty())
        return;
    if(folder[folder.GetLen() - 1] != TJS_W('/'))
        folder += TJS_W("/");

    ttstr local = TVPGetLocallyAccessibleName(folder);
    if(local.IsEmpty())
        return; // not locally accessible (e.g. in-archive path): ignore

    if(local[local.GetLen() - 1] != TJS_W('/'))
        local += TJS_W("/");

    TVPAddAutoPath(folder);

    TVPGetLocalFileListAt(
        local, [&](const ttstr &, tTVPLocalFileInfo *info) {
            if(!(info->Mode & S_IFDIR))
                return;
            TVPAddAutoPathRecursive(
                folder + info->NativeName + TJS_W("/"), depth + 1);
        });
}

void TVPAddAutoPathRecursive(const ttstr &name) {
    TVPAddAutoPathRecursive(name, 0);
}

//---------------------------------------------------------------------------
// index a single autopath (archive sub-dir or folder) into TVPAutoPathTable.
// used both by the full rebuild and by the incremental add path.
// caller must hold TVPCreateStreamCS.
// returns the number of entries indexed from this path.
static tjs_uint TVPIndexAutoPathIntoTable(const ttstr &path, tTVPAutoPathTable &table) {
    tjs_uint count = 0;

    const tjs_char *sharp_pos = TJS_strchr(path.c_str(), TVPArchiveDelimiter);
    if(sharp_pos) {
        // this storagename indicates a file in an archive

        ttstr arcname(path, (int)(sharp_pos - path.c_str()));
        ttstr in_arc_name(sharp_pos + 1);
        tTVPArchive::NormalizeInArchiveStorageName(in_arc_name);
        tjs_int in_arc_name_len = in_arc_name.GetLen();

        tTVPArchive *arc = nullptr;
        try {
            arc = TVPArchiveCache.Get(arcname);
        } catch(...) {
            TVPAddLog(ttstr(TJS_W("(warning) Cannot open archive: ")) + arcname);
            return 0;
        }
        if(!arc) return 0;

        try {
            tjs_uint storagecount = arc->GetCount();

            tjs_int i = arc->GetFirstIndexStartsWith(in_arc_name);
            if(i != -1) {
                for(; i < (tjs_int)storagecount; i++) {
                    ttstr name = arc->GetName(i);

                    if(name.StartsWith(in_arc_name)) {
                        if(!TJS_strchr(name.c_str() + in_arc_name_len,
                                       TJS_W('/'))) {
                            ttstr sname = TVPExtractStorageName(name);
                            tTVPArchive::NormalizeInArchiveStorageName(sname);
                            table.Add(sname, path);
                            count++;
                        }
                    } else {
                        break;
                    }
                }
            }

            // xp3hnp fallback: index hashed subdirectories and hashed leaves when present
            if(arc->HasHnpEntries()) {
                const ttstr arcBase(path, (int)(sharp_pos - path.c_str()) + 1);
                if(in_arc_name_len > 0) {
                    const ttstr dhashPrefix = xp3hnp::PathHashHexLower(in_arc_name) + TJS_W("/");
                    tjs_int hi = arc->GetFirstIndexStartsWith(dhashPrefix);
                    if(hi != -1) {
                        const ttstr dhashPath = arcBase + dhashPrefix;
                        for(; hi < (tjs_int)storagecount; hi++) {
                            ttstr name = arc->GetName(hi);
                            if(!name.StartsWith(dhashPrefix)) break;
                            if(!TJS_strchr(name.c_str() + dhashPrefix.GetLen(), TJS_W('/'))) {
                                ttstr sname = TVPExtractStorageName(name);
                                tTVPArchive::NormalizeInArchiveStorageName(sname);
                                table.Add(sname, dhashPath);
                                count++;
                            }
                        }
                    }
                } else {
                    // Indexing archive root: also expose leaves inside 16-hex hashed subdirs
                    // (e.g. syslangtext_*.ini in 0c691c2b20712471/)
                    for(tjs_uint hi = 0; hi < storagecount; hi++) {
                        ttstr name = arc->GetName(hi);
                        const tjs_char *np = name.c_str();
                        const tjs_char *sl = TJS_strchr(np, TJS_W('/'));
                        if(sl && !TJS_strchr(sl + 1, TJS_W('/'))) {
                            const size_t dirLen = static_cast<size_t>(sl - np);
                            if(xp3hnp::IsHexLen(np, dirLen, 16)) {
                                ttstr dhashPath = arcBase + ttstr(np, static_cast<tjs_int>(dirLen + 1));
                                ttstr sname(sl + 1);
                                tTVPArchive::NormalizeInArchiveStorageName(sname);
                                table.Add(sname, dhashPath);
                                count++;
                            }
                        }
                    }
                }
            }
        } catch(...) {
            throw;
        }
    } else {
        // normal folder
        class tLister : public iTVPStorageLister {
        public:
            std::vector<ttstr> list;

            void Add(const ttstr &file) override { list.push_back(file); }
        } lister;

        TVPStorageMediaManager.GetListAt(path, &lister);
        for(auto &i : lister.list) {
            ttstr sname = i;
            tTVPArchive::NormalizeInArchiveStorageName(sname);
            table.Add(sname, path);
            count++;
        }
    }

    return count;
}

//---------------------------------------------------------------------------
// All folders of an archive that is open already, over what was laid before. False when it cannot be read: then nothing of it counts.
bool TVPOverlayArchive(const ttstr &archive, const std::set<std::u16string> &folders, bool above) {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
    tjs_char delimiter[2] = { TVPArchiveDelimiter, 0 };
    const ttstr base = archive + ttstr(delimiter);
    tTVPAutoPathTable names, paths;
    try {
        for(const auto &f : folders)
            TVPIndexAutoPathIntoTable(base + ttstr(reinterpret_cast<const tjs_char *>(f.c_str()), static_cast<tjs_int>(f.size())), names);
        if(above) {
            tTVPArchive *arc = TVPArchiveCache.Get(archive);
            if(!arc) return false;
            for(tjs_uint i = 0; i < arc->GetCount(); ++i) {
                ttstr n = arc->GetName(i);
                tTVPArchive::NormalizeInArchiveStorageName(n);
                paths.Add(n, base);
            }
        }
    } catch(...) {
        return false;
    }
    for(auto &[k, v] : names.Map) TVPOverlayTable.Add(k, v);
    for(auto &[k, v] : paths.Map) TVPOverlayPaths.Add(k, v);
    TVPAutoPathCache.Clear();
    return true;
}

//---------------------------------------------------------------------------
static tjs_uint TVPRebuildAutoPathTable() {
    // rebuild auto path table
    if(AutoPathTableInit)
        return 0;

    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    if(AutoPathTableInit)
        return 0; // re-check, may have been rebuilt while waiting for CS

    TVPAutoPathTable.Clear();

    tjs_uint64 tick = TVPGetTickCount();
    TVPAddLog((const tjs_char *)TVPInfoRebuildingAutoPath);

    tjs_uint totalcount = 0;

    for(const auto &path : TVPAutoPathList) {
        totalcount += TVPIndexAutoPathIntoTable(path);
    }

    tjs_uint64 endtick = TVPGetTickCount();

    TVPAddLog(ttstr(TJS_W("(info) Total ")) + ttstr((tjs_int)totalcount) +
              TJS_W(" file(s) found, ") +
              ttstr((tjs_int)TVPAutoPathTable.GetCount()) +
              TJS_W(" file(s) activated.") + TJS_W(" (") +
              ttstr((tjs_int)(endtick - tick)) + TJS_W("ms)"));

    AutoPathTableInit = true;

    return totalcount;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPGetPlacedPath
//---------------------------------------------------------------------------
ttstr TVPGetPlacedPath(const ttstr &_name) {
    // search path and return the path which the "name" is placed.
    // returned name is normalized. returns empty string if the
    // storage is not found.
    ttstr name = _name;
    if(name.StartsWith(TJS_W("lzfs://./"))) {
        name = ttstr(name.c_str() + 9);
    } else if(name.StartsWith(TJS_W("lzfs://"))) {
        name = ttstr(name.c_str() + 7);
    }
#if 0 // needn't
    if(!TVPClearAutoPathCacheCallbackInit)
    {
        TVPAddCompactEventHook(&TVPClearAutoPathCacheCallback);
        TVPClearAutoPathCacheCallbackInit = true;
    }
#endif

    ttstr *incache = TVPAutoPathCache.FindAndTouch(name);
    if(incache) {
        if(*incache == TVP_AUTOPATH_CACHE_MISS_MARKER)
            return {};
        return *incache; // found in cache
    }

    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    if(TVPOverlayPaths.GetCount() && !TJS_strstr(name.c_str(), TJS_W("://")) && !TJS_strchr(name.c_str(), TVPArchiveDelimiter)) {
        ttstr inside(name);
        tTVPArchive::NormalizeInArchiveStorageName(inside);
        if(const ttstr *archive = TVPOverlayPaths.Find(inside)) {
            const ttstr place = *archive + inside;
            TVPAutoPathCache.Add(name, place);
            return place;
        }
    }

    ttstr normalized(TVPNormalizeStorageName(name));

    bool found = TVPIsExistentStorageNoSearchNoNormalize(normalized);
    if(found) {
        // found in current folder
        TVPAutoPathCache.Add(name, normalized);
        return normalized;
    }

    // not found in current folder
    // search through auto path table

            ttstr storagename = TVPExtractStorageName(normalized);
            tTVPArchive::NormalizeInArchiveStorageName(storagename);

            TVPRebuildAutoPathTable(); // ensure auto path table
            ttstr *result = TVPOverlayTable.Find(storagename);
            if(!result) result = TVPAutoPathTable.Find(storagename);
    if(result) {
        // found in table
        ttstr found = *result + storagename;
        TVPAutoPathCache.Add(name, found);
        return found;
    }

    // xp3hnp fallback: lookup BLAKE2s-256(leaf + "xp3hnp") in overlay/autopath tables
    if(!storagename.IsEmpty() && !xp3hnp::IsHexLen(storagename.c_str(), static_cast<size_t>(storagename.GetLen()), 64)) {
        const ttstr fhash = xp3hnp::FileHashHexLower(storagename);
        ttstr *hres = TVPOverlayTable.Find(fhash);
        if(!hres) hres = TVPAutoPathTable.Find(fhash);
        if(hres) {
            ttstr found = *hres + fhash;
            TVPAutoPathCache.Add(name, found);
            return found;
        }
    }

    // Transparent alias fallback: try dx_ and dxlow_ prefixes (common in E-mote / emotedx archives)
    // debug.krkr2.dxnames 0: as the original, which knows no such names
    if(PERF_SWITCH("dxnames", 1) && !storagename.StartsWith(TJS_W("dx_")) && !storagename.StartsWith(TJS_W("dxlow_"))) {
        ttstr dxName = ttstr(TJS_W("dx_")) + storagename;
        result = TVPAutoPathTable.Find(dxName);
        if(result) {
            if(D3DTrace::on()) D3DTrace::count("a name that is there only as dx_"); // EffectLog.h
            ttstr found = *result + dxName;
            TVPAutoPathCache.Add(name, found);
            return found;
        }

        ttstr dxlowName = ttstr(TJS_W("dxlow_")) + storagename;
        result = TVPAutoPathTable.Find(dxlowName);
        if(result) {
            if(D3DTrace::on()) D3DTrace::count("a name that is there only as dxlow_"); // EffectLog.h
            ttstr found = *result + dxlowName;
            TVPAutoPathCache.Add(name, found);
            return found;
        }
    }

    // If no extension was specified, try appending .psb / dx_*.psb
    ttstr ext = TVPExtractStorageExt(storagename);
    if(ext.IsEmpty()) {
        ttstr psbName = storagename + ttstr(TJS_W(".psb"));
        result = TVPAutoPathTable.Find(psbName);
        if(result) {
            ttstr found = *result + psbName;
            TVPAutoPathCache.Add(name, found);
            return found;
        }

        ttstr dxPsbName = ttstr(TJS_W("dx_")) + storagename + ttstr(TJS_W(".psb"));
        result = TVPAutoPathTable.Find(dxPsbName);
        if(result) {
            ttstr found = *result + dxPsbName;
            TVPAutoPathCache.Add(name, found);
            return found;
        }
    }

    // not found
    TVPAutoPathCache.Add(name, TVP_AUTOPATH_CACHE_MISS_MARKER);
    return {};
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPSearchPlacedPath
//---------------------------------------------------------------------------
ttstr TVPSearchPlacedPath(const ttstr &name) {
    ttstr place = TVPGetPlacedPath(name);
    if(place.IsEmpty())
        TVPThrowExceptionMessage(TVPCannotFindStorage, name);
    return place;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPIsExistentStorage
//---------------------------------------------------------------------------
bool TVPIsExistentStorage(const ttstr &_name) {
    ttstr name = _name;
    if(name.StartsWith(TJS_W("lzfs://./"))) {
        name = ttstr(name.c_str() + 9);
    } else if(name.StartsWith(TJS_W("lzfs://"))) {
        name = ttstr(name.c_str() + 7);
    }
    if(!TVPGetPlacedPath(name).IsEmpty())
        return true;
    ttstr pure = TVPExtractStorageName(name);
    if(pure.GetLen() > 4) {
        ttstr ext = ttstr(pure.c_str() + pure.GetLen() - 4).AsLowerCase();
        if(ext == TJS_W(".dll") || ext == TJS_W(".tpm"))
            return ncbAutoRegister::HasModule(pure);
    }
    return false;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPCreateStream
//---------------------------------------------------------------------------
static tTJSBinaryStream *_TVPCreateStream(const ttstr &__name,
                                          tjs_uint32 flags) {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    ttstr _name = __name;
    if(_name.StartsWith(TJS_W("lzfs://./"))) {
        _name = ttstr(_name.c_str() + 9);
    } else if(_name.StartsWith(TJS_W("lzfs://"))) {
        _name = ttstr(_name.c_str() + 7);
    }

    ttstr name;

    tjs_uint32 access = flags & TJS_BS_ACCESS_MASK;
    if(access == TJS_BS_WRITE)
        name = TVPNormalizeStorageName(_name);
    else
        name = TVPGetPlacedPath(_name); // file must exist

    if(name.IsEmpty()) {
        if(access >= 1)
            TVPRemoveFromStorageCache(_name);
        TVPThrowExceptionMessage(TVPCannotOpenStorage, _name);
    }

    // does name contain > ?
    const tjs_char *sharp_pos = TJS_strchr(name.c_str(), TVPArchiveDelimiter);
    if(sharp_pos) {
        // this storagename indicates a file in an archive
        if((flags & TJS_BS_ACCESS_MASK) != TJS_BS_READ)
            TVPThrowExceptionMessage(TVPCannotWriteToArchive);

        ttstr arcname(name, (int)(sharp_pos - name.c_str()));

        tTVPArchive *arc;
        tTJSBinaryStream *stream;
        arc = TVPArchiveCache.Get(arcname);
        try {
            ttstr in_arc_name(sharp_pos + 1);
            tTVPArchive::NormalizeInArchiveStorageName(in_arc_name);
            stream = arc->CreateStream(in_arc_name);
            if(!stream) // damaged; nobody looks whether there is one
                TVPThrowExceptionMessage(TVPCannotOpenStorage, _name);
        } catch(...) {
            arc->Release();
            if(access >= 1)
                TVPRemoveFromStorageCache(_name);
            throw;
        }
        if(access >= 1)
            TVPRemoveFromStorageCache(_name);
        arc->Release();
        return stream;
    }

    tTJSBinaryStream *stream;
    try {
        stream = TVPStorageMediaManager.Open(name, flags);
    } catch(...) {
        if(access >= 1)
            TVPRemoveFromStorageCache(_name);
        throw;
    }
    if(access >= 1)
        TVPRemoveFromStorageCache(_name);
    return stream;
}

tTJSBinaryStream *TVPCreateStream(const ttstr &_name, tjs_uint32 flags) {
    try {
        return _TVPCreateStream(_name, flags);
    } catch(eTJSScriptException &e) {
        if(TJS_strchr(_name.c_str(), '#'))
            e.AppendMessage(
                TJS_W("[") +
                TVPFormatMessage(TVPFilenameContainsSharpWarn, _name) +
                TJS_W("]"));
        throw;
    } catch(eTJSScriptError &e) {
        if(TJS_strchr(_name.c_str(), '#'))
            e.AppendMessage(
                TJS_W("[") +
                TVPFormatMessage(TVPFilenameContainsSharpWarn, _name) +
                TJS_W("]"));
        throw;
    } catch(eTJSError &e) {
        if(TJS_strchr(_name.c_str(), '#'))
            e.AppendMessage(
                TJS_W("[") +
                TVPFormatMessage(TVPFilenameContainsSharpWarn, _name) +
                TJS_W("]"));
        throw;
    } catch(...) {
        // check whether the filename contains '#' (former delimiter
        // for archive filename before 2.19 beta 14)
        if(TJS_strchr(_name.c_str(), '#'))
            TVPAddLog(TVPFormatMessage(TVPFilenameContainsSharpWarn, _name));
        throw;
    }
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPClearStorageCaches
//---------------------------------------------------------------------------
void TVPClearStorageCaches() {
    TVPClearXP3SegmentCache();
    TVPClearAutoPathSearchCache();
}
//---------------------------------------------------------------------------

void TVPSetAutoPathCacheMaxCount(tjs_uint max_count) {
    if(max_count < 1)
        max_count = 1;
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
    TVPAutoPathCache.SetMaxCount(max_count);
}

tjs_uint TVPGetAutoPathCacheCount() {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
    return TVPAutoPathCache.GetCount();
}

tjs_uint TVPGetAutoPathCacheLimit() {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
    return TVPAutoPathCache.GetMaxCount();
}

tjs_uint TVPGetAutoPathTableCount() {
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
    return TVPAutoPathTable.GetCount();
}

void TVPRemoveFromStorageCache(const ttstr &name) {
    TVPAutoPathCache.Delete(name);
}

//---------------------------------------------------------------------------
// tTJSNC_Storages
//---------------------------------------------------------------------------
tjs_uint32 tTJSNC_Storages::ClassID = -1;

tTJSNC_Storages::tTJSNC_Storages() :
    inherited(TJS_W("Storages")){
        // registration of native members

        TJS_BEGIN_NATIVE_MEMBERS(Storages) TJS_DECL_EMPTY_FINALIZE_METHOD
            //----------------------------------------------------------------------

            //-- methods

            //----------------------------------------------------------------------
            TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ addAutoPath){
                if(numparams < 1) return TJS_E_BADPARAMCOUNT;

ttstr path = *param[0];

TVPAddAutoPath(path);

if(result)
    result->Clear();

return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ addAutoPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ addAutoPathRecursive) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    TVPAddAutoPathRecursive(path);

    if(result)
        result->Clear();

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ addAutoPathRecursive)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ removeAutoPath) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    TVPRemoveAutoPath(path);

    if(result)
        result->Clear();

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ removeAutoPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ getFullPath) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = TVPNormalizeStorageName(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ getFullPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ getPlacedPath) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = TVPGetPlacedPath(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ getPlacedPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ isExistentStorage) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = (tjs_int)TVPIsExistentStorage(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ isExistentStorage)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ extractStorageExt) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = TVPExtractStorageExt(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ extractStorageExt)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ extractStorageName) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = TVPExtractStorageName(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ extractStorageName)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ extractStoragePath) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = TVPExtractStoragePath(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ extractStoragePath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ chopStorageExt) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if(result)
        *result = TVPChopStorageExt(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ chopStorageExt)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ clearArchiveCache) {
    TVPClearArchiveCache();
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ clearArchiveCache)
//----------------------------------------------------------------------
TJS_END_NATIVE_MEMBERS
}

//---------------------------------------------------------------------------
tTJSNativeInstance *tTJSNC_Storages::CreateNativeInstance() {
    // this class cannot create an instance
    TVPThrowExceptionMessage(TVPCannotCreateInstance);

    return nullptr;
}
//---------------------------------------------------------------------------
