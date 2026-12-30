/* log - append lines to %SystemRoot%\Temp\munchnfc.log (or the service account's temp folder) */
#pragma once

void LogOpen();
void LogClose();
void LogF(_In_z_ _Printf_format_string_ const char *Format, ...);

// Control packets are logged whole; of data packets, which hold what a tag contains, only the size.
void LogPacket(_In_z_ const char *Direction, _In_reads_bytes_(Length) const unsigned char *Packet, size_t Length);
