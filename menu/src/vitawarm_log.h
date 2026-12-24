#ifndef VITAWARM_LOG_H
#define VITAWARM_LOG_H

/*
 * Optional log. Callers only copy a short line into a fixed ring and never wait or touch a file.
 * A low-priority thread checks for ux0:data/VitaWarm and does all file access.
 */

/** Starts the writer. The menu works without a log if this fails. */
void vitawarm_log_start();

/** Queues one line. Drops it when the log is off, the ring is full, or the ring is busy. */
void vitawarm_log_line(const char* line);

/** Queues "<tag> 0xXXXXXXXX". */
void vitawarm_log_value(const char* tag, int value);

/** Stops the writer. False means its thread may still be running. Can be called again. */
bool vitawarm_log_stop();

#endif
