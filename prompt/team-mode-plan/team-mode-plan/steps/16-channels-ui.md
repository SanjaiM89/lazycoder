# 16 - Channels screen
In Team Mode add a "Channels" button. One card per app: icon, name, status dot (Connected, Not set up, Error), masked token field(s), Connect, Remove.
"Pair my account" calls `pair.start`, shows the 6-digit code large with a countdown and the text "Send /pair CODE to your bot".
Below: linked accounts with Unlink.
Tokens go to the keyring (the same entries the bridge reads); never show them again.
The app starts and stops the bridge process and shows its last error.
A switch "Send completion reports" per app.
Use the colors from step 07.

**Test:** set up Telegram from this screen only, pair, unlink, confirm the bot then ignores you.
