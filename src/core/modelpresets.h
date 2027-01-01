#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct HouseModel {
  QString displayName;
  QString upstreamId;
};

QString defaultLazyCodeBaseUrl();
QString defaultLazyCodeModel();
// Resolves the LazyCode API key from runtime env vars or optional build-time
// secret (LAZYCODER_API_KEY). Never hardcoded in source control.
QString defaultLazyCodeApiKey();

// True for the hosted LazyCode gateway and the local Worker dev endpoint.
bool isLazyCodeGatewayBaseUrl(const QString &baseUrl);
// True when token is a JWT whose exp claim is still in the future.
bool isUsableWebsiteToken(const QString &token);
// Chooses the credential for a model endpoint. Custom endpoints use the
// manually configured key; the LazyCode gateway prefers a fresh sign-in token,
// then a manual lc- portal key / usable JWT, then the env/build default key.
QString resolveEndpointApiKey(const QString &baseUrl, const QString &manualApiKey,
                              const QString &websiteToken);

QVector<HouseModel> houseModels();
QString houseGroupLabel();
QStringList claudePresetModels();
QString houseDisplayForModel(const QString &rawModel);
QString houseUpstreamForDisplay(const QString &displayName);
bool isHouseModel(const QString &engine, const QString &engineModel);

} // namespace lazycoder
