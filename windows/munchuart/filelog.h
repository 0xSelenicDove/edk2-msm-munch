/* filelog - append lines to a text file under \SystemRoot\Temp.  Set MUNCH_LOG_NAME per project. */
#pragma once

// Does nothing above PASSIVE_LEVEL.
void LogF(const char *Format, ...);
