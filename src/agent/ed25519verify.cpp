#include "agent/ed25519verify.h"

#include <cstring>

extern "C" {
#include "third_party/tweetnacl.h"
}

namespace lazycoder {

bool verifyEd25519(const QByteArray &message, const QByteArray &signatureData,
                   const QByteArray &publicKey32, bool rawSignature)
{
  QByteArray signature = rawSignature ? signatureData : QByteArray::fromBase64(signatureData);
  if (signature.size() != 64 || publicKey32.size() != 32) return false;
  // crypto_sign_open expects signed message (signature || message), and writes
  // the recovered message into a separate buffer so the input is not clobbered.
  QByteArray signedMessage;
  signedMessage.reserve(64 + message.size());
  signedMessage.append(signature);
  signedMessage.append(message);
  QByteArray opened(signedMessage.size(), '\0');
  unsigned long long openedLen = 0;
  const int rc = crypto_sign_open(
      reinterpret_cast<unsigned char *>(opened.data()), &openedLen,
      reinterpret_cast<const unsigned char *>(signedMessage.constData()),
      static_cast<unsigned long long>(signedMessage.size()),
      reinterpret_cast<const unsigned char *>(publicKey32.constData()));
  return rc == 0 && openedLen == static_cast<unsigned long long>(message.size());
}

} // namespace lazycoder
