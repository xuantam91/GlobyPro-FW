#pragma once

namespace globy {

struct IGlobyHost;

class GlobyMcpTools {
public:
    static void RegisterAll(IGlobyHost* host);

private:
    static void RegisterIp2QrCodeTool(IGlobyHost* host);
    static void RegisterAlarmTools(IGlobyHost* host);
    static void RegisterMusicTools(IGlobyHost* host);
    static void RegisterRadioTools(IGlobyHost* host);
    static void RegisterSdMusicTools(IGlobyHost* host);
    static void RegisterFocusTools(IGlobyHost* host);
    static void RegisterLearnTools(IGlobyHost* host);
};

} // namespace globy
