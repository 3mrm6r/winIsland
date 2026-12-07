#include "config.h"
#include "json.h"
#include <algorithm>

static std::wstring ConfigPath() { return DataDir() + L"\\config.json"; }

void Config::Load() {
    std::string text;
    if (!ReadAllBytes(ConfigPath(), text)) return;
    json::Value root;
    if (!json::Parse(text, root) || !root.IsObject()) return;

    if (auto* st = root.Find("settings")) {
        s.mediaCollapsed = st->GetBool("mediaCollapsed", s.mediaCollapsed);
        s.visualizer = st->GetBool("visualizer", s.visualizer);
        s.replaceVolumeOsd = st->GetBool("replaceVolumeOsd", s.replaceVolumeOsd);
        s.showOsd = st->GetBool("showOsd", s.showOsd);
        s.hideFullscreen = st->GetBool("hideFullscreen", s.hideFullscreen);
        s.privacyDots = st->GetBool("privacyDots", s.privacyDots);
        s.batteryAlerts = st->GetBool("batteryAlerts", s.batteryAlerts);
        s.claudeDoneAlerts = st->GetBool("claudeDoneAlerts", s.claudeDoneAlerts);
        s.followActive = st->GetBool("followActive", s.followActive);
        s.peekOnHover = st->GetBool("peekOnHover", s.peekOnHover);
        s.glass = st->GetBool("glass", s.glass);
        s.downloadAlerts = st->GetBool("downloadAlerts", s.downloadAlerts);
        s.messageAlerts = st->GetBool("messageAlerts", s.messageAlerts);
        s.serverAlerts = st->GetBool("serverAlerts", s.serverAlerts);
        s.githubAlerts = st->GetBool("githubAlerts", s.githubAlerts);
        s.dockEdge = std::clamp((int)st->GetNum("dockEdge", s.dockEdge), 0, 3);
        s.dockPos = std::clamp(st->GetNum("dockPos", s.dockPos), 0.0, 1.0);
        s.dockMonitor = Widen(st->GetStr("dockMonitor"));
        s.mini = st->GetBool("mini", s.mini);
        s.perfMode = (int)st->GetNum("perfMode", s.perfMode);
        s.chargeLimit = (int)st->GetNum("chargeLimit", s.chargeLimit);
        s.pomoWork = (int)st->GetNum("pomoWork", s.pomoWork);
        s.pomoBreak = (int)st->GetNum("pomoBreak", s.pomoBreak);
        s.timerMinutes = (int)st->GetNum("timerMinutes", s.timerMinutes);
    }
    seeded = root.GetBool("seeded", false);
    apps.clear();
    if (auto* a = root.Find("apps"); a && a->IsArray())
        for (auto& it : a->arr) {
            ShortcutDef d{Widen(it.GetStr("name")), Widen(it.GetStr("target"))};
            if (!d.target.empty()) apps.push_back(std::move(d));
        }
    shelf.clear();
    if (auto* sh = root.Find("shelf"); sh && sh->IsArray())
        for (auto& it : sh->arr)
            if (it.IsString()) shelf.push_back(Widen(it.str));
}

void Config::Save() const {
    json::Value root = json::Value::MakeObject();
    auto& st = root["settings"];
    st = json::Value::MakeObject();
    st["mediaCollapsed"] = json::Value::MakeBool(s.mediaCollapsed);
    st["visualizer"] = json::Value::MakeBool(s.visualizer);
    st["replaceVolumeOsd"] = json::Value::MakeBool(s.replaceVolumeOsd);
    st["showOsd"] = json::Value::MakeBool(s.showOsd);
    st["hideFullscreen"] = json::Value::MakeBool(s.hideFullscreen);
    st["privacyDots"] = json::Value::MakeBool(s.privacyDots);
    st["batteryAlerts"] = json::Value::MakeBool(s.batteryAlerts);
    st["claudeDoneAlerts"] = json::Value::MakeBool(s.claudeDoneAlerts);
    st["followActive"] = json::Value::MakeBool(s.followActive);
    st["peekOnHover"] = json::Value::MakeBool(s.peekOnHover);
    st["glass"] = json::Value::MakeBool(s.glass);
    st["downloadAlerts"] = json::Value::MakeBool(s.downloadAlerts);
    st["messageAlerts"] = json::Value::MakeBool(s.messageAlerts);
    st["serverAlerts"] = json::Value::MakeBool(s.serverAlerts);
    st["githubAlerts"] = json::Value::MakeBool(s.githubAlerts);
    st["dockEdge"] = json::Value::MakeNumber(s.dockEdge);
    st["dockPos"] = json::Value::MakeNumber(s.dockPos);
    st["dockMonitor"] = json::Value::MakeString(Narrow(s.dockMonitor));
    st["mini"] = json::Value::MakeBool(s.mini);
    st["perfMode"] = json::Value::MakeNumber(s.perfMode);
    st["chargeLimit"] = json::Value::MakeNumber(s.chargeLimit);
    st["pomoWork"] = json::Value::MakeNumber(s.pomoWork);
    st["pomoBreak"] = json::Value::MakeNumber(s.pomoBreak);
    st["timerMinutes"] = json::Value::MakeNumber(s.timerMinutes);
    root["seeded"] = json::Value::MakeBool(seeded);

    auto& a = root["apps"];
    a = json::Value::MakeArray();
    for (auto& d : apps) {
        json::Value o = json::Value::MakeObject();
        o["name"] = json::Value::MakeString(Narrow(d.name));
        o["target"] = json::Value::MakeString(Narrow(d.target));
        a.arr.push_back(std::move(o));
    }
    auto& sh = root["shelf"];
    sh = json::Value::MakeArray();
    for (auto& f : shelf) sh.arr.push_back(json::Value::MakeString(Narrow(f)));

    WriteAllBytesAtomic(ConfigPath(), json::Serialize(root));
}
