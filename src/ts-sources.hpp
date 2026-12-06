#pragma once
// OBS sources the dock puts in the streamer's scene for them. First one: the
// TangiStream alerts overlay, a Browser source on the server's alerts page
// (/api/v1/obs/profile → "alerts": url, width, height, sourceName).
//
// Call on OBS's UI thread (TsApi's callbacks run there).
#include <QJsonObject>
#include <QString>

namespace ts {

enum class AlertsResult {
	Failed,  // *err says why, in the streamer's words
	Added,   // a new source, or the existing one put in this scene
	Updated, // already in this scene: its page and size refreshed
};

/** Make (or refresh) the alerts Browser source and put it in the scene being edited. Its sound
 *  goes through OBS (Control audio via OBS, monitored so the streamer hears it too): an alert
 *  read aloud is only on stream if OBS's mixer has it. `uuid` gets the source's id. */
AlertsResult addAlertsSource(const QJsonObject &alerts, QString *err, QString *uuid = nullptr);

} // namespace ts
