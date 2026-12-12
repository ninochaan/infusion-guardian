/* ig.h - shared constants for Infusion Guardian components. */
#ifndef IG_H
#define IG_H
#define IG_DEV_PATH      "/dev/infusion"
#define IG_GUARDIAN_NAME "infusion/guardian"
#define IG_PULSE_HB      (_PULSE_CODE_MINAVAIL + 1)  /* pumpctl -> guardian */
#define IG_PERIOD_MS     10                          /* 100 Hz control loop */
#define IG_HB_EVERY      10                          /* heartbeat every 100 ms */
#define IG_HB_TIMEOUT_MS 450                         /* guardian declares fault */
#endif
