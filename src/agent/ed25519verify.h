// Ed25519 signature verification for the signed MCP registry manifest.
// Uses vendored public-domain TweetNaCl (patched to 32-bit u32) so both Linux
// and Windows builds verify signatures without OpenSSL or system libraries.
#pragma once

#include <QByteArray>

namespace lazycoder {

bool verifyEd25519(const QByteArray &message, const QByteArray &signatureBase64OrRaw,
                   const QByteArray &publicKey32, bool rawSignature = false);

} // namespace lazycoder
