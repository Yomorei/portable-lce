#include "DLCManager.h"

#include <wchar.h>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <utility>

#include "DLCFile.h"
#include "DLCReader.h"
#include "DLCPack.h"
#include "app/common/Game.h"
#include "app/common/GameRules/GameRuleManager.h"
#include "app/common/UI/ConsoleUIController.h"
#include "minecraft/client/Minecraft.h"
#include "minecraft/client/skins/TexturePackRepository.h"
#include "platform/fs/fs.h"
#include "platform/profile/profile.h"
#include "platform/storage/storage.h"
#include "simdutf.h"
#include "strings.h"
#include "util/StringHelpers.h"

// 4jcraft, this is the size of wchar_t on disk
// the DLC was created on windows, with wchar_t beeing 2 bytes and UTF-16
static const std::size_t DLC_WCHAR_BIN_SIZE = 2;

std::string dlc_read_wstring(const void* data) {
    const char16_t* chars = static_cast<const char16_t*>(data);
    const char16_t* end = chars;
    while (*end != 0) {
        ++end;
    }

    const std::size_t len16 = static_cast<std::size_t>(end - chars);
    std::string result(simdutf::utf8_length_from_utf16le(chars, len16), '\0');
    auto len = simdutf::convert_utf16le_to_utf8(chars, len16, result.data());
    result.resize(len);

    return result;
}

namespace {
std::string getMountedDlcReadPath(const std::string& path) {
    std::string readPath = path;

#if 1
    const std::string mountedPath =
        PlatformStorage.GetMountedPath(path.c_str());
    if (!mountedPath.empty()) {
        readPath = mountedPath;
    }
#endif

    return readPath;
}

bool readOwnedDlcFile(const std::string& path, std::uint8_t** ppData,
                      unsigned int* pBytesRead) {
    *ppData = nullptr;
    *pBytesRead = 0;

    const std::string readPath = getMountedDlcReadPath(path);
    const std::size_t fSize = PlatformFilesystem.fileSize(readPath);
    if (fSize == 0 || fSize > std::numeric_limits<unsigned int>::max()) {
        return false;
    }

    std::uint8_t* data = new std::uint8_t[fSize];
    auto result = PlatformFilesystem.readFile(readPath, data, fSize);
    if (result.status != IPlatformFilesystem::ReadStatus::Ok) {
        delete[] data;
        return false;
    }

    *ppData = data;
    *pBytesRead = static_cast<unsigned int>(result.bytesRead);
    return true;
}
}  // namespace

const char* DLCManager::wchTypeNamesA[] = {
    "DISPLAYNAME",
    "THEMENAME",
    "FREE",
    "CREDIT",
    "CAPEPATH",
    "BOX",
    "ANIM",
    "PACKID",
    "NETHERPARTICLECOLOUR",
    "ENCHANTTEXTCOLOUR",
    "ENCHANTTEXTFOCUSCOLOUR",
    "DATAPATH",
    "PACKVERSION",
};

DLCManager::DLCManager() {
    // m_bNeedsUpdated = true;
    m_bNeedsCorruptCheck = true;
}

DLCManager::~DLCManager() {
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        DLCPack* pack = *it;
        delete pack;
    }
}

DLCManager::EDLCParameterType DLCManager::getParameterType(
    const std::string& paramName) {
    EDLCParameterType type = e_DLCParamType_Invalid;

    for (unsigned int i = 0; i < e_DLCParamType_Max; ++i) {
        if (paramName.compare(wchTypeNamesA[i]) == 0) {
            type = (EDLCParameterType)i;
            break;
        }
    }

    return type;
}

unsigned int DLCManager::getPackCount(EDLCType type /*= e_DLCType_All*/) {
    unsigned int packCount = 0;
    if (type != e_DLCType_All) {
        for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
            DLCPack* pack = *it;
            if (pack->getDLCItemsCount(type) > 0) {
                ++packCount;
            }
        }
    } else {
        packCount = static_cast<unsigned int>(m_packs.size());
    }
    return packCount;
}

void DLCManager::addPack(DLCPack* pack) { m_packs.push_back(pack); }

void DLCManager::removePack(DLCPack* pack) {
    if (pack != nullptr) {
        auto it = find(m_packs.begin(), m_packs.end(), pack);
        if (it != m_packs.end()) m_packs.erase(it);
        delete pack;
    }
}

void DLCManager::removeAllPacks(void) {
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        DLCPack* pack = (DLCPack*)*it;
        delete pack;
    }

    m_packs.clear();
}

void DLCManager::LanguageChanged(void) {
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        DLCPack* pack = (DLCPack*)*it;
        // update the language
        pack->UpdateLanguage();
    }
}

DLCPack* DLCManager::getPack(const std::string& name) {
    DLCPack* pack = nullptr;
    // uint32_t currentIndex = 0;
    DLCPack* currentPack = nullptr;
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        currentPack = *it;
        std::string wsName = currentPack->getName();

        if (wsName.compare(name) == 0) {
            pack = currentPack;
            break;
        }
    }
    return pack;
}

DLCPack* DLCManager::getPack(unsigned int index,
                             EDLCType type /*= e_DLCType_All*/) {
    DLCPack* pack = nullptr;
    if (type != e_DLCType_All) {
        unsigned int currentIndex = 0;
        DLCPack* currentPack = nullptr;
        for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
            currentPack = *it;
            if (currentPack->getDLCItemsCount(type) > 0) {
                if (currentIndex == index) {
                    pack = currentPack;
                    break;
                }
                ++currentIndex;
            }
        }
    } else {
        if (index >= m_packs.size()) {
            app.DebugPrintf(
                "DLCManager: Trying to access a DLC pack beyond the range of "
                "valid packs\n");
            assert(0);
        }
        pack = m_packs[index];
    }

    return pack;
}

unsigned int DLCManager::getPackIndex(DLCPack* pack, bool& found,
                                      EDLCType type /*= e_DLCType_All*/) {
    unsigned int foundIndex = 0;
    found = false;
    if (pack == nullptr) {
        app.DebugPrintf(
            "DLCManager: Attempting to find the index for a nullptr pack\n");
        // assert(0);
        return foundIndex;
    }
    if (type != e_DLCType_All) {
        unsigned int index = 0;
        for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
            DLCPack* thisPack = *it;
            if (thisPack->getDLCItemsCount(type) > 0) {
                if (thisPack == pack) {
                    found = true;
                    foundIndex = index;
                    break;
                }
                ++index;
            }
        }
    } else {
        unsigned int index = 0;
        for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
            DLCPack* thisPack = *it;
            if (thisPack == pack) {
                found = true;
                foundIndex = index;
                break;
            }
            ++index;
        }
    }
    return foundIndex;
}

unsigned int DLCManager::getPackIndexContainingSkin(const std::string& path,
                                                    bool& found) {
    unsigned int foundIndex = 0;
    found = false;
    unsigned int index = 0;
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        DLCPack* pack = *it;
        if (pack->getDLCItemsCount(e_DLCType_Skin) > 0) {
            if (pack->doesPackContainSkin(path)) {
                foundIndex = index;
                found = true;
                break;
            }
            ++index;
        }
    }
    return foundIndex;
}

DLCPack* DLCManager::getPackContainingSkin(const std::string& path) {
    DLCPack* foundPack = nullptr;
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        DLCPack* pack = *it;
        if (pack->getDLCItemsCount(e_DLCType_Skin) > 0) {
            if (pack->doesPackContainSkin(path)) {
                foundPack = pack;
                break;
            }
        }
    }
    return foundPack;
}

DLCSkinFile* DLCManager::getSkinFile(const std::string& path) {
    DLCSkinFile* foundSkinfile = nullptr;
    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        DLCPack* pack = *it;
        foundSkinfile = pack->getSkinFile(path);
        if (foundSkinfile != nullptr) {
            break;
        }
    }
    return foundSkinfile;
}

unsigned int DLCManager::checkForCorruptDLCAndAlert(
    bool showMessage /*= true*/) {
    unsigned int corruptDLCCount = m_dwUnnamedCorruptDLCCount;
    DLCPack* pack = nullptr;
    DLCPack* firstCorruptPack = nullptr;

    for (auto it = m_packs.begin(); it != m_packs.end(); ++it) {
        pack = *it;
        if (pack->IsCorrupt()) {
            ++corruptDLCCount;
            if (firstCorruptPack == nullptr) firstCorruptPack = pack;
        }
    }

    // gotta fix this someday
    if (corruptDLCCount > 0 && showMessage) {
        unsigned int uiIDA[1];
        uiIDA[0] = IDS_CONFIRM_OK;
        if (corruptDLCCount == 1 && firstCorruptPack != nullptr) {
            // pass in the pack format string
            char wchFormat[132];
            snprintf(wchFormat, 132, "%s\n\n%%s",
                     firstCorruptPack->getName().c_str());

            IPlatformStorage::EMessageResult result = ui.RequestErrorMessage(
                IDS_CORRUPT_DLC_TITLE, IDS_CORRUPT_DLC, uiIDA, 1,
                PlatformProfile.GetPrimaryPad(), nullptr, nullptr, wchFormat);

        } else {
            IPlatformStorage::EMessageResult result = ui.RequestErrorMessage(
                IDS_CORRUPT_DLC_TITLE, IDS_CORRUPT_DLC_MULTIPLE, uiIDA, 1,
                PlatformProfile.GetPrimaryPad());
        }
    }

    SetNeedsCorruptCheck(false);

    return corruptDLCCount;
}

// bool DLCManager::readDLCDataFile(unsigned int& dwFilesProcessed,
//                                  const std::string& path, DLCPack* pack,
//                                  bool fromArchive) {
//     return readDLCDataFile(dwFilesProcessed,
//                            std::filesystem::path(path).string(), pack,
//                            fromArchive);
// }

bool DLCManager::readDLCDataFile(unsigned int& dwFilesProcessed,
                                 const std::string& path, DLCPack* pack,
                                 bool fromArchive) {
    std::uint8_t* rawData = nullptr;
    unsigned int bytesRead = 0;

    if (fromArchive) {
        if (app.getArchiveFileSize(path) < 0) return false;

        const auto bytes = app.getArchiveFile(path);
        if (bytes.empty() || bytes.size() > std::numeric_limits<unsigned int>::max())
            return false;

        bytesRead = static_cast<unsigned int>(bytes.size());
        rawData = new std::uint8_t[bytesRead];
        std::memcpy(rawData, bytes.data(), bytesRead);
    } else if (!readOwnedDlcFile(path, &rawData, &bytesRead)) {
        app.DebugPrintf("Failed to open DLC data file %s\n", path.c_str());
        pack->SetIsCorrupt(true);
        SetNeedsCorruptCheck(true);
        return false;
    }

    std::unique_ptr<std::uint8_t[]> data(rawData);
    if (!processDLCDataFile(dwFilesProcessed, data.get(), bytesRead, pack)) {
        app.DebugPrintf("Invalid DLC data: %s\n", path.c_str());
        pack->SetIsCorrupt(true);
        SetNeedsCorruptCheck(true);
        return false;
    }

    pack->SetDataPointer(std::move(data));
    return true;
}

bool DLCManager::processDLCDataFile(unsigned int& dwFilesProcessed,
                                    std::uint8_t* pbData, unsigned int dwLength,
                                    DLCPack* pack) {
    std::vector<dlc_reader::Entry> entries;

    if (!dlc_reader::read(pbData, dwLength, CURRENT_DLC_VERSION_NUM,
                         e_DLCType_Max, e_DLCType_TexturePack, entries))
        return false;

    const auto populate = [&](auto&& self,
                              const std::vector<dlc_reader::Entry>& files,
                              DLCPack* target,
                              unsigned int& processed) -> void {
        for (const auto& entry : files) {
            DLCPack* child = nullptr;
            DLCFile* file = nullptr;

            if (entry.type == e_DLCType_TexturePack) {
                child = new DLCPack(target->getName(), target->getLicenseMask());
            } else if (entry.type != e_DLCType_PackConfig) {
                file = target->addFile(static_cast<EDLCType>(entry.type),
                                       entry.path);
            }

            for (const auto& [name, value] : entry.params) {
                const auto type = getParameterType(name);
                if (type == e_DLCParamType_Invalid) continue;

                if (entry.type == e_DLCType_PackConfig)
                    target->addParameter(type, value);
                else if (file)
                    file->addParameter(type, value);
                else if (child)
                    child->addParameter(type, value);
            }

            if (child) {
                unsigned int childProcessed = 0;
                self(self, entry.children, child, childProcessed);

                if (childProcessed == 0) {
                    delete child;
                } else {
                    target->addChildPack(child);

                    if (child->getDLCItemsCount(e_DLCType_Texture) > 0)
                        Minecraft::GetInstance()->skins->addTexturePackFromDLC(
                            child, child->GetPackId());
                }
                ++processed;
            } else if (file) {
                file->addData(entry.data, entry.size);

                if (entry.type == e_DLCType_Skin)
                    app.vSkinNames.push_back(entry.path);

                ++processed;
            }
        }

        if (target->getDLCItemsCount(e_DLCType_GameRules) > 0 ||
            target->getDLCItemsCount(e_DLCType_GameRulesHeader) > 0)
            app.m_gameRules.loadGameRules(target);
    };

    populate(populate, entries, pack, dwFilesProcessed);
    return true;
}

std::uint32_t DLCManager::retrievePackIDFromDLCDataFile(const std::string& path,
                                                        DLCPack* pack) {
    std::uint32_t packId = 0;

    unsigned int bytesRead = 0;
    std::uint8_t* pbData = nullptr;
    if (!readOwnedDlcFile(path, &pbData, &bytesRead)) {
        return 0;
    }
    packId = retrievePackID(pbData, bytesRead, pack);
    delete[] pbData;

    return packId;
}

std::uint32_t DLCManager::retrievePackID(std::uint8_t* pbData,
                                         unsigned int dwLength, DLCPack*) {
    std::vector<dlc_reader::Entry> entries;

    if (!dlc_reader::read(pbData, dwLength, CURRENT_DLC_VERSION_NUM,
                         e_DLCType_Max, e_DLCType_TexturePack, entries))
        return 0;

    for (const auto& entry : entries) {
        if (entry.type != e_DLCType_PackConfig) continue;

        for (const auto& [name, value] : entry.params) {
            if (getParameterType(name) != e_DLCParamType_PackId) continue;

            std::uint32_t id = 0;
            std::istringstream stream(value);
            stream >> id;
            return id;
        }
    }
    return 0;
}
