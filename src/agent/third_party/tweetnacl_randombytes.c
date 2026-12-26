// TweetNaCl references randombytes() from its keypair/signing helpers. LazyCode
// only verifies registry signatures at runtime and generates signing keys in
// the Node publish script, so this stub is never used for key generation.
#include <stddef.h>

void randombytes(unsigned char *p, unsigned long long n)
{
  for (unsigned long long i = 0; i < n; ++i) p[i] = 0;
}
