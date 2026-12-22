#include "DLCAudioFile.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>

#include "DLCManager.h"
#include "DLCReader.h"
#include "app/common/DLC/DLCFile.h"
#include "app/common/Game.h"
#include "platform/XboxStubs.h"
#include "platform/renderer/renderer.h"
#include "platform/storage/storage.h"
#include "util/StringHelpers.h"

DLCAudioFile::DLCAudioFile(const std::string& path)
    : DLCFile(DLCManager::e_DLCType_Audio, path) {
    m_pbData = nullptr;
    m_dataBytes = 0;
}

void DLCAudioFile::addData(std::uint8_t* pbData, std::uint32_t dataBytes) {
    m_pbData = pbData;
    m_dataBytes = dataBytes;

    processDLCDataFile(pbData, dataBytes);
}

std::uint8_t* DLCAudioFile::getData(std::uint32_t& dataBytes) {
    dataBytes = m_dataBytes;
    return m_pbData;
}

const char* DLCAudioFile::wchTypeNamesA[] = {
    "CUENAME",
    "CREDIT",
};

DLCAudioFile::EAudioParameterType DLCAudioFile::getParameterType(
    const std::string& paramName) {
    EAudioParameterType type = e_AudioParamType_Invalid;

    for (int i = 0; i < e_AudioParamType_Max; ++i) {
        if (paramName.compare(wchTypeNamesA[i]) == 0) {
            type = (EAudioParameterType)i;
            break;
        }
    }

    return type;
}

void DLCAudioFile::addParameter(EAudioType type, EAudioParameterType ptype,
                                const std::string& value) {
    switch (ptype) {
        case e_AudioParamType_Credit:  // If this parameter exists, then mark
                                       // this as free
            // add it to the DLC credits list

            // we'll need to justify this text since we don't have a lot of room
            // for lines of credits
            {
                // don't look for duplicate in the music credits

                // if(app.AlreadySeenCreditText(value)) break;

                int maximumChars = 55;

                bool bIsSDMode = !PlatformRenderer.IsHiDef() &&
                                 !PlatformRenderer.IsWidescreen();

                if (bIsSDMode) {
                    maximumChars = 45;
                }

                switch (XGetLanguage()) {
                    case XC_LANGUAGE_JAPANESE:
                    case XC_LANGUAGE_TCHINESE:
                    case XC_LANGUAGE_KOREAN:
                        maximumChars = 35;
                        break;
                }
                std::string creditValue = value;
                while (creditValue.length() > maximumChars) {
                    unsigned int i = 1;
                    while (i < creditValue.length() &&
                           (i + 1) <= maximumChars) {
                        i++;
                    }
                    int iLast = (int)creditValue.find_last_of(" ", i);
                    switch (XGetLanguage()) {
                        case XC_LANGUAGE_JAPANESE:
                        case XC_LANGUAGE_TCHINESE:
                        case XC_LANGUAGE_KOREAN:
                            iLast = maximumChars;
                            break;
                        default:
                            iLast = (int)creditValue.find_last_of(" ", i);
                            break;
                    }

                    // if a space was found, include the space on this line
                    if (iLast != i) {
                        iLast++;
                    }

                    app.AddCreditText((creditValue.substr(0, iLast)).c_str());
                    creditValue = creditValue.substr(iLast);
                }
                app.AddCreditText(creditValue.c_str());
            }
            break;
        case e_AudioParamType_Cuename:
            m_parameters[type].push_back(value);
            // m_parameters[(int)type] = value;
            break;
        default:
            break;
    }
}

bool DLCAudioFile::processDLCDataFile(std::uint8_t* pbData,
                                      std::uint32_t dataLength) {
    std::vector<dlc_reader::Entry> entries;

    if (!dlc_reader::read(pbData, dataLength, CURRENT_AUDIO_VERSION_NUM,
                          e_AudioType_Max, e_AudioType_Max, entries)) {
        app.DebugPrintf("Invalid DLC audio data\n");
        return false;
    }

    for (const auto& entry : entries) {
        for (const auto& [name, value] : entry.params) {
            const auto type = getParameterType(name);
            if (type != e_AudioParamType_Invalid)
                addParameter(static_cast<EAudioType>(entry.type), type, value);
        }
    }

    return true;
}

int DLCAudioFile::GetCountofType(DLCAudioFile::EAudioType eType) {
    return m_parameters[eType].size();
}

std::string& DLCAudioFile::GetSoundName(int iIndex) {
    int iWorldType = e_AudioType_Overworld;
    while (iIndex >= m_parameters[iWorldType].size()) {
        iIndex -= m_parameters[iWorldType].size();
        iWorldType++;
    }
    return m_parameters[iWorldType].at(iIndex);
}
