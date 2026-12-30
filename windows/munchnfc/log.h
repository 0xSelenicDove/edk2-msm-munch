/* log - append lines to %SystemRoot%\Temp\munchnfc.log (or the service account's temp folder) */
#pragma once

void LogOpen();
void LogClose();
void LogF(_In_z_ _Printf_format_string_ const char *Format, ...);

// Of data packets, which hold what a tag contains, only the size is logged.  Of the notifications that
// carry a tag's serial number, only the start, which says what kind of tag it is.
void LogPacket(_In_z_ const char *Direction, _In_reads_bytes_(Length) const unsigned char *Packet, size_t Length);
