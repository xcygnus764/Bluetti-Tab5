// Sending the logs (one ZIP) to the developer's Discord channel by webhook.
// The sender's nickname is required: without one nothing is sent.
#pragma once
#include <stdbool.h>

void bluetti_logsend_begin(void);           // start the sender task (after Wi-Fi is started)
bool bluetti_logsend_configured(void);      // a webhook is built in
void bluetti_logsend_nick(char *out, int n);  // "" = not set
void bluetti_logsend_set_nick(const char *nick);
// Ask for a send now (from the Tab5 screen). False: no nickname / not built in / already busy.
bool bluetti_logsend_now(void);
// 0 idle, 1 sending, 2 sent, 3 failed (msg: why), 4 waiting for Wi-Fi
int bluetti_logsend_state(char *msg, int n);
// Automatic send after an abnormal restart (crash, watchdog, power dip): on / off
bool bluetti_logsend_auto(void);
bool bluetti_logsend_last_crashed(void);  // the previous send ended in a restart
void bluetti_logsend_set_auto(bool on);
