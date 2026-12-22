#include "StdStorage.h"

#include <zlib.h>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "platform/fs/fs.h"

namespace platform_internal {
IPlatformStorage& PlatformStorage_get() {
    static StdStorage instance;
    return instance;
}
}  // namespace platform_internal

static XMARKETPLACE_CONTENTOFFER_INFO s_dummyOffer = {};
static XCONTENT_DATA s_dummyContentData = {};

StdStorage::StdStorage() {
    std::filesystem::create_directories(gameHDDDir);
    std::strncpy(this->m_szSaveUniqueName, basePath.string().c_str(),
                 sizeof(this->m_szSaveUniqueName) - 1);
}

void StdStorage::Init(unsigned int uiSaveVersion,
                      const char* pwchDefaultSaveName, char* pszSavePackName,
                      int iMinimumSaveSize,
                      std::function<int(const ESavingMessage, int)> callback,
                      const char* szGroupID) {}

// MARK: Savefile Load/Store

void StdStorage::ResetSaveData() {
    free(m_pSaveData);
    m_pSaveData = nullptr;
    m_uiSaveSize = 0;
    m_thumbnailData.clear();
}

void StdStorage::SetSaveTitle(const char* pwchDefaultSaveName) {
    const auto uniqueName =
        std::format("{:%Y%m%d%H%M%S}", std::chrono::system_clock::now());

    strncpy(m_szSaveUniqueName, uniqueName.c_str(),
            sizeof(m_szSaveUniqueName) - 1);
    m_szSaveUniqueName[sizeof(m_szSaveUniqueName) - 1] = '\0';

    snprintf(m_szSaveTitle, sizeof(m_szSaveTitle), "%s", pwchDefaultSaveName);
}

bool StdStorage::GetSaveUniqueNumber(int* piVal) {
    if (m_szSaveUniqueName[0] == '\0') {
        return 0;
    }

    int year, month, day, hour, minute;
    sscanf(&m_szSaveUniqueName[4], "%02d%02d%02d%02d%02d", &year, &month, &day,
           &hour, &minute);

    *piVal = 2678400 * year + 86400 * month + 3600 * day + 60 * hour + minute;

    return true;
}

bool StdStorage::GetSaveUniqueFilename(char* pszName) {
    if (m_szSaveUniqueName[0] == '\0') {
        return false;
    }

    memset(pszName, 0, 14);
    for (int i = 0; i < 12; i++) {
        pszName[i] = m_szSaveUniqueName[i + 2];
    }

    return true;
}

void StdStorage::SetSaveUniqueFilename(char* szFilename) {
    snprintf(m_szSaveUniqueName, sizeof(m_szSaveUniqueName), "%s", szFilename);
}

bool StdStorage::GetSaveDisabled(void) { return m_bIsSafeDisabled; }
void StdStorage::SetSaveDisabled(bool bDisable) {
    m_bIsSafeDisabled = bDisable;
}

unsigned int StdStorage::GetSaveSize() { return m_uiSaveSize; }

void StdStorage::GetSaveData(void* pvData, unsigned int* puiBytes) {
    if (pvData && m_pSaveData && m_uiSaveSize) {
        memmove(pvData, m_pSaveData, m_uiSaveSize);
        *puiBytes = m_uiSaveSize;
    } else {
        *puiBytes = 0;
    }
}

void* StdStorage::AllocateSaveData(unsigned int uiBytes) {
    free(m_pSaveData);

    m_pSaveData = malloc(uiBytes);
    m_uiSaveSize = m_pSaveData ? uiBytes : 0;

    return m_pSaveData;
}

void StdStorage::SetSaveImages(std::uint8_t* pbThumbnail,
                               unsigned int thumbnailBytes,
                               std::uint8_t* pbImage, unsigned int imageBytes,
                               std::uint8_t* pbTextData,
                               unsigned int textDataBytes) {
    m_thumbnailData.clear();
    if (!pbThumbnail || thumbnailBytes < 20) return;

    auto* iend = pbThumbnail + thumbnailBytes - 12;
    if (memcmp(iend, "\0\0\0\0IEND", 8) != 0) return;

    m_thumbnailData.assign(pbThumbnail, iend);

    auto appendU32 = [this](std::uint32_t value) {
        for (int shift = 24; shift >= 0; shift -= 8)
            m_thumbnailData.push_back(
                static_cast<std::uint8_t>(value >> shift));
    };

    if (pbTextData && textDataBytes) {
        const auto* end = pbTextData + textDataBytes;
        const std::uint8_t* key = pbTextData;

        while (key < end) {
            const auto* sep = std::find(key, end, std::uint8_t{0});
            if (sep == end || sep == key || sep - key > 79) break;

            const auto* valueEnd = std::find(sep + 1, end, std::uint8_t{0});
            const auto length = static_cast<std::uint32_t>(valueEnd - key);

            appendU32(length);
            const size_t offset = m_thumbnailData.size();

            m_thumbnailData.insert(m_thumbnailData.end(), {'t', 'E', 'X', 't'});
            m_thumbnailData.insert(m_thumbnailData.end(), key, valueEnd);

            appendU32(static_cast<std::uint32_t>(
                crc32(0, m_thumbnailData.data() + offset, length + 4)));

            key = valueEnd == end ? end : valueEnd + 1;
        }
    }

    m_thumbnailData.insert(m_thumbnailData.end(), iend,
                           pbThumbnail + thumbnailBytes);
}

static bool writeSaveFile(const std::filesystem::path& path,
                          const std::filesystem::path& temporary,
                          const void* data, std::size_t size) {
    if (!data || !size) return false;

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;

    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(static_cast<const char*>(data), size);
    file.close();

    if (file) {
        std::filesystem::rename(temporary, path, error);
        if (!error) return true;
    }

    std::filesystem::remove(temporary, error);
    return false;
}

StdStorage::ESaveGameState StdStorage::SaveSaveData(
    std::function<int(const bool)> callback) {
    std::filesystem::path saveDir = this->gameHDDDir / m_szSaveUniqueName;

    // save file
    std::filesystem::path saveFile =
        saveDir / (std::string(this->m_szSaveTitle) + ".ms");
    const auto temporary = gameHDDDir / (saveDir.filename().string() + ".tmp");
    if (!writeSaveFile(saveFile, temporary, m_pSaveData, m_uiSaveSize)) {
        fprintf(stderr, "StdStorage: failed to write save file\n");
        if (callback) callback(false);
        return StdStorage::ESaveGame_Idle;
    }

    // thumbnail
    if (!m_thumbnailData.empty()) {
        std::filesystem::path thumbDir = saveDir / "thumbnails";
        std::filesystem::path thumbFile = thumbDir / "thumbData.png";
        if (!writeSaveFile(thumbFile, thumbDir / "thumbData.png.tmp",
                           m_thumbnailData.data(), m_thumbnailData.size())) {
            fprintf(stderr, "StdStorage: failed to write thumbnail file\n");
        }
        m_thumbnailData.clear();
    }

    if (callback) callback(true);
    return StdStorage::ESaveGame_Idle;
}

StdStorage::ESaveGameState StdStorage::LoadSaveData(
    PSAVE_INFO pSaveInfo, std::function<int(const bool, const bool)> callback) {
    SetSaveUniqueFilename(pSaveInfo->UTF8SaveFilename);
    snprintf(m_szSaveTitle, sizeof(m_szSaveTitle), "%.*s",
             static_cast<int>(sizeof(pSaveInfo->UTF8SaveTitle)),
             pSaveInfo->UTF8SaveTitle);

    AllocateSaveData(pSaveInfo->metaData.dataSize);

    std::filesystem::path saveDir = this->gameHDDDir / m_szSaveUniqueName;
    std::error_code error;

    // find first regular file in the save directory and assume that's the save
    // file.
    std::filesystem::path saveFile;
    for (std::filesystem::directory_iterator it(saveDir, error), end;
         !error && it != end; it.increment(error)) {
        if (it->is_regular_file(error)) {
            saveFile = it->path();
            break;  // @Patoke todo: add fail case?
        }
    }

    bool success = false;
    if (m_pSaveData && m_uiSaveSize && !error && !saveFile.empty()) {
        std::ifstream file(saveFile, std::ios::binary);
        success = static_cast<bool>(
            file.read(static_cast<char*>(m_pSaveData), m_uiSaveSize));
    }

    if (!success) {
        ResetSaveData();
        fprintf(stderr, "StdStorage: failed to read save file\n");
    }

    if (callback) callback(false, success);

    return StdStorage::ESaveGame_Idle;
}

StdStorage::ESaveGameState StdStorage::GetSavesInfo(
    int iPad,
    std::function<int(SAVE_DETAILS* pSaveDetails, const bool)> callback,
    char* pszSavePackName) {
    ClearSavesInfo();
    m_pSaveDetails = new SAVE_DETAILS{};

    if (!std::filesystem::exists(this->gameHDDDir)) {
        printf("StdStorage: saves directory does not exist\n");
        m_bHasSaveDetails = true;
        if (callback) callback(m_pSaveDetails, true);
        return StdStorage::ESaveGame_Idle;
    }

    int save_dir_count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(gameHDDDir)) {
        if (entry.is_directory()) ++save_dir_count;
    }

    if (save_dir_count > 0) {
        m_pSaveDetails->SaveInfoA = new SAVE_INFO[save_dir_count];
        memset(m_pSaveDetails->SaveInfoA, 0,
               sizeof(SAVE_INFO) * save_dir_count);

        int i = 0;
        for (const auto& saveDir :
             std::filesystem::directory_iterator(gameHDDDir)) {
            if (!saveDir.is_directory()) continue;

            const std::string dirFilename = saveDir.path().filename().string();

            strncpy(m_pSaveDetails->SaveInfoA[i].UTF8SaveFilename,
                    dirFilename.c_str(),
                    sizeof(m_pSaveDetails->SaveInfoA[i].UTF8SaveFilename) - 1);

            // @Patoke add: find the first regular file to use as the save title
            // @Patoke todo: ideally check the extension too, but this is good
            // enough for now
            char szTitleName[256] = {0};
            std::filesystem::path saveFilePath;

            for (const auto& fileEntry :
                 std::filesystem::directory_iterator(saveDir.path())) {
                if (fileEntry.is_regular_file()) {
                    saveFilePath = fileEntry.path();

                    // strip extension
                    std::string stem = saveFilePath.stem().string();
                    strncpy(szTitleName, stem.c_str(), sizeof(szTitleName) - 1);
                    break;
                }
            }

            if (saveFilePath.empty()) continue;

            // display title from the save name
            // TODO(PLCE): this doesn't seem to match MinecraftConsoles, is
            // there an alternate metadata source for this?
            strncpy(m_pSaveDetails->SaveInfoA[i].UTF8SaveTitle, szTitleName,
                    sizeof(m_pSaveDetails->SaveInfoA[i].UTF8SaveTitle) - 1);

            // file size
            if (!saveFilePath.empty() &&
                std::filesystem::exists(saveFilePath)) {
                m_pSaveDetails->SaveInfoA[i].metaData.dataSize =
                    static_cast<uint32_t>(
                        std::filesystem::file_size(saveFilePath));
            }

            // @Patoke todo: a save can have multiple thumbnails, implement this
            // behaviour
            std::filesystem::path thumbPath =
                saveDir.path() / "thumbnails" / "thumbData.png";
            if (!std::filesystem::exists(thumbPath)) {
                m_pSaveDetails->SaveInfoA[i].metaData.thumbnailSize = 0;
            } else {
                m_pSaveDetails->SaveInfoA[i].metaData.thumbnailSize =
                    static_cast<uint32_t>(
                        std::filesystem::file_size(thumbPath));
            }

            ++m_pSaveDetails->iSaveC;
            ++i;
        }
    }

    m_bHasSaveDetails = true;
    if (callback) callback(m_pSaveDetails, true);

    return StdStorage::ESaveGame_Idle;
}

PSAVE_DETAILS StdStorage::ReturnSavesInfo() {
    if (m_bHasSaveDetails)
        return m_pSaveDetails;
    else
        return nullptr;
}

void StdStorage::ClearSavesInfo() {
    m_bHasSaveDetails = false;
    if (m_pSaveDetails) {
        if (m_pSaveDetails->SaveInfoA) {
            for (unsigned int i = 0; i < m_pSaveDetails->iSaveC; ++i) {
                delete[] m_pSaveDetails->SaveInfoA[i].thumbnailData;
            }
            delete[] m_pSaveDetails->SaveInfoA;
            m_pSaveDetails->SaveInfoA = nullptr;
            m_pSaveDetails->iSaveC = 0;
        }
        delete m_pSaveDetails;
        m_pSaveDetails = 0;
    }
}

StdStorage::ESaveGameState StdStorage::LoadSaveDataThumbnail(
    PSAVE_INFO pSaveInfo,
    std::function<int(std::uint8_t* thumbnailData, unsigned int thumbnailBytes)>
        callback) {
    if (pSaveInfo == nullptr) return StdStorage::ESaveGame_Idle;

    unsigned int thumbSize = pSaveInfo->metaData.thumbnailSize;
    if (thumbSize > 0 && pSaveInfo->thumbnailData == nullptr) {
        std::filesystem::path thumbPath = this->gameHDDDir /
                                          pSaveInfo->UTF8SaveFilename /
                                          "thumbnails" / "thumbData.png";

        std::ifstream file(thumbPath, std::ios::binary);
        if (file.is_open()) {
            pSaveInfo->thumbnailData = new uint8_t[thumbSize];
            if (!file.read(reinterpret_cast<char*>(pSaveInfo->thumbnailData),
                           thumbSize) ||
                static_cast<unsigned int>(file.gcount()) != thumbSize) {
                delete[] pSaveInfo->thumbnailData;
                pSaveInfo->thumbnailData = nullptr;
            }
        }
    }

    if (callback) {
        callback(
            pSaveInfo->thumbnailData,
            pSaveInfo->thumbnailData ? pSaveInfo->metaData.thumbnailSize : 0);
    }
    return StdStorage::ESaveGame_GetSaveThumbnail;
}

StdStorage::ESaveGameState StdStorage::DeleteSaveData(
    PSAVE_INFO pSaveInfo, std::function<int(const bool)> callback) {
    std::filesystem::path baseDir =
        this->gameHDDDir / pSaveInfo->UTF8SaveFilename;
    std::filesystem::path thumbDir = baseDir / "thumbnails";

    // nuke all non-directory files directly under the save directory
    if (std::filesystem::exists(baseDir)) {
        for (const auto& entry : std::filesystem::directory_iterator(baseDir)) {
            if (entry.is_regular_file()) {
                std::filesystem::remove(entry.path());
                break;
            }
        }
    }

    std::filesystem::remove_all(thumbDir);
    std::filesystem::remove(baseDir);

    PSAVE_INFO m_pDeleteInfo = pSaveInfo;
    assert(
        (m_pDeleteInfo >= &m_pSaveDetails->SaveInfoA[0]) &&
        (m_pDeleteInfo < &m_pSaveDetails->SaveInfoA[m_pSaveDetails->iSaveC]));

    uint64_t index = pSaveInfo - this->m_pSaveDetails->SaveInfoA;
    delete[] pSaveInfo->thumbnailData;

    for (int j = index; j < this->m_pSaveDetails->iSaveC - 1; ++j) {
        this->m_pSaveDetails->SaveInfoA[j] =
            this->m_pSaveDetails->SaveInfoA[j + 1];
    }
    --this->m_pSaveDetails->iSaveC;

    callback(true);

    return StdStorage::ESaveGame_Idle;
}

// these are all more or less stubs, but that's alright for now
bool StdStorage::SetSaveDevice(std::function<int(const bool)> callback,
                               bool bForceResetOfSaveDevice) {
    return true;
}
void StdStorage::SetSaveDeviceSelected(unsigned int uiPad, bool bSelected) {
    // XUI only
}
bool StdStorage::GetSaveDeviceSelected(unsigned int iPad) {
    // XUI only
    return true;
}
StdStorage::ESaveGameState StdStorage::DoesSaveExist(bool* pbExists) {
    *pbExists = true;
    return ESaveGame_Idle;
}
bool StdStorage::EnoughSpaceForAMinSaveGame() {
    // other platforms did this too
    return true;
}

// MARK: CDLC

// Offers - these are stubbed since we don't care about the marketplace
XMARKETPLACE_CONTENTOFFER_INFO InternalContentOfferInfo;

void StdStorage::RegisterMarketplaceCountsCallback(
    std::function<int(StdStorage::DLC_TMS_DETAILS*, int)> callback) {
    // unused
}
StdStorage::EDLCStatus StdStorage::GetDLCOffers(
    int iPad, std::function<int(int, std::uint32_t, int)> callback,
    std::uint32_t dwOfferTypesBitmask) {
    return EDLC_Idle;
}
unsigned int StdStorage::CancelGetDLCOffers() { return 0; }

void StdStorage::ClearDLCOffers() {}
XMARKETPLACE_CONTENTOFFER_INFO& StdStorage::GetOffer(unsigned int dw) {
    return InternalContentOfferInfo;
}
int StdStorage::GetOfferCount() { return 0; }
unsigned int StdStorage::InstallOffer(int iOfferIDC, std::uint64_t* ullOfferIDA,
                                      std::function<int(int, int)> callback,
                                      bool bTrial) {
    return 0;
}
unsigned int StdStorage::GetAvailableDLCCount(int iPad) { return 0; }

// the good stuff
void StdStorage::Tick(void) {
    if (m_iHasNewInstalledDLCs) {
        m_iHasNewInstalledDLCs = false;
        auto callback = std::move(m_pInstalledDLCFunc);
        if (callback)
            callback(static_cast<int>(m_vInstalledDLCs.size()),
                     m_iInstalledDLCPad);
    }
    if (m_iHasNewMountedDLCs) {
        m_iHasNewMountedDLCs = false;
        auto callback = std::move(m_pMountedDLCFunc);
        if (callback) callback(m_iMountedDLCPad, 0, m_dwLicenseMask);
    }
}

void StdStorage::SetDLCPackageRoot(char* pszDLCRoot) {
    strcpy(this->m_szPackageRoot, pszDLCRoot);
}
StdStorage::EDLCStatus StdStorage::GetInstalledDLC(
    int iPad, std::function<int(int, int)> callback) {
    if (m_iHasNewInstalledDLCs) return StdStorage::EDLC_Pending;

    m_vInstalledDLCs.clear();
    m_pInstalledDLCFunc = std::move(callback);
    m_iInstalledDLCPad = iPad;
    m_iHasNewInstalledDLCs = true;

    // MinecrafftConsoles falls back to Windows64/DLC if nothing was found
    std::filesystem::path dlcDir;
    if (std::filesystem::is_directory(basePath / "Windows64Media/DLC")) {
        dlcDir = basePath / "Windows64Media/DLC";
    } else if (std::filesystem::is_directory(basePath / "Windows64/DLC")) {
        dlcDir = basePath / "Windows64/DLC";
    } else {
        fprintf(stderr, "No DLC directory, can't have any DLC installed\n");
        return StdStorage::EDLC_Pending;
    }

    for (const auto& entry : std::filesystem::directory_iterator(dlcDir)) {
        if (!entry.is_directory()) continue;

        const std::string name = entry.path().filename().string();
        if (name.empty() || name[0] == '.') continue;

        XCONTENT_DATA data{};
        std::snprintf(data.szFileName, sizeof(data.szFileName), "%s/%s",
                      dlcDir.string().c_str(), name.c_str());
        std::snprintf(data.szDisplayName, 256, "%s", name.c_str());

        data.DeviceID = 0;
        data.dwContentType = 0;

        m_vInstalledDLCs.push_back(data);
    }

    std::sort(m_vInstalledDLCs.begin(), m_vInstalledDLCs.end(),
              [](const XCONTENT_DATA& a, const XCONTENT_DATA& b) {
                  return std::strcmp(a.szDisplayName, b.szDisplayName) < 0;
              });
    return StdStorage::EDLC_Pending;
}
XCONTENT_DATA& StdStorage::GetDLC(unsigned int dw) {
    return m_vInstalledDLCs[dw];
}
std::uint32_t StdStorage::MountInstalledDLC(
    int iPad, std::uint32_t dwDLC,
    std::function<int(int, std::uint32_t, std::uint32_t)> callback,
    const char* szMountDrive) {
    if (m_iHasNewMountedDLCs || dwDLC >= m_vInstalledDLCs.size()) return 1;

    UnmountInstalledDLC(szMountDrive);
    m_pMountedDLCFunc = std::move(callback);
    m_iMountedDLCPad = iPad;
    m_szMountPath = szMountDrive ? szMountDrive : m_szPackageRoot;
    m_uiCurrentMappedDLC = dwDLC;

    const char* dlcdirPath = m_vInstalledDLCs[m_uiCurrentMappedDLC].szFileName;
    m_vDLCDriveMappings.emplace_back(dlcdirPath, m_szMountPath);

    m_iHasNewMountedDLCs = true;

    return 997;
}
unsigned int StdStorage::UnmountInstalledDLC(const char* szMountDrive) {
    const std::string szDrive = szMountDrive ? szMountDrive : m_szPackageRoot;

    for (auto it = m_vDLCDriveMappings.begin(); it != m_vDLCDriveMappings.end();
         ++it) {
        if (it->m_szMountPath == szDrive) {
            m_vDLCDriveMappings.erase(it);
            return 0;
        }
    }
    return 0;
}
void StdStorage::GetMountedDLCFileList(const char* szMountDrive,
                                       std::vector<std::string>& fileList) {
    const std::string dlcDir = GetMountedPath(
        std::string(szMountDrive ? szMountDrive : m_szPackageRoot) + ":");
    if (dlcDir.empty()) return;

    for (const auto& entry : std::filesystem::directory_iterator(dlcDir)) {
        const auto extension = entry.path().extension();
        if (entry.is_regular_file() &&
            (extension == ".pck" || extension == ".PCK"))
            fileList.push_back(entry.path().string());
    }
}

// this is used by java/File.h to enable acccessing mounted TPACK:/ directories
// extracted from .pck files while the game is running in the DLC folder
std::string StdStorage::GetMountedPath(std::string szMount) {
    for (size_t ch = 0; ch < szMount.size(); ++ch) {
        if (szMount[ch] == '/' || szMount[ch] == '\\') return "";

        if (szMount[ch] == ':') {
            const std::string driveName = szMount.substr(0, ch);
            for (const auto& mapping : m_vDLCDriveMappings) {
                if (mapping.m_szMountPath == driveName) {
                    std::string newPath = mapping.m_szDirectoryPath;
                    newPath += szMount.substr(ch + 1);
                    return newPath;
                }
            }
            break;
        }
    }
    return "";
}

// MARK: Split Save Stubs

int StdStorage::AddSubfile(int regionIndex) {
    (void)regionIndex;
    return 0;
}
unsigned int StdStorage::GetSubfileCount() { return 0; }
void StdStorage::GetSubfileDetails(unsigned int i, int* regionIndex,
                                   void** data, unsigned int* size) {
    (void)i;
    if (regionIndex) *regionIndex = 0;
    if (data) *data = 0;
    if (size) *size = 0;
}
void StdStorage::ResetSubfiles() {}
void StdStorage::UpdateSubfile(int index, void* data, unsigned int size) {
    (void)index;
    (void)data;
    (void)size;
}
void StdStorage::SaveSubfiles(std::function<int(const bool)> callback) {
    if (callback) callback(true);
}
StdStorage::ESaveGameState StdStorage::GetSaveState() { return ESaveGame_Idle; }
void StdStorage::ContinueIncompleteOperation() {}
