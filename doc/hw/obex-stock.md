# Application parameters of the stock's OBEX server

EL71v45, read in Ghidra. FW89's server is in [../obex.md](../obex.md).

An Application Parameters header (0x4C) holds entries of a tag, a length and a value, numbers big-endian.
`Obex_ParseAppParams` A0681EE0 reads them in order into one request; a later operation replaces an earlier
one. An entry longer than the header is cut to it. An operation it can't read, or a wrong length of 0x37
or 0x39, ends the reading and makes the request a refused one.

| # | Fact | Source | Confidence |
|---|---|---|---|
| 1 | Tags: 0x31 format a drive, 0x32 capacity (1) or free space (2), 0x33 default folders, 0x34 `copy` or `move`, 0x35 source, 0x36 destination, 0x37 offset (4 bytes), 0x38 permissions, 0x39 checksum (4 bytes), 0x66 a value of a drive that isn't identified, 0x73 a folder's size. Others are skipped. | A0681EE0 | high |
| 2 | A PUT runs 0x31, 0x33, 0x34 and 0x38. With 0x32, 0x37, 0x39, 0x66, 0x73 or an entry it couldn't read it answers C4 and touches no file. | `ObexApp_PutAppParam` A0680D9C, `Obex_HandlePutEnd` A0681054 | high |
| 3 | A final PUT with NAME, no body and no such operation deletes the file. The type `x-obex/object-profile` gets C3. | A0681054 | high |
| 4 | **Checksum:** a GET with NAME and 0x39, length 4: the number of bytes to read from the start of the file. The answer is A0 with an Application Parameters header `39 02 <CRC>`, the CRC big-endian. Fewer bytes in the file end it early. | `ObexApp_GetAppParam` A0681324, `Obex_CalcFileCrc16` A07193F8 | high |
| 5 | The CRC starts at 0xFFFF, takes the low bit first with the polynomial 0x8408 (table at A0821812) and is inverted at the end: CRC-16/X.25, 0x906E for `123456789`. No byte read gives 0. | A07193F8, A00A3ECA, bytes at A0821812 | high |
| 6 | If the file can't be opened or read, the answer is C4. | A0681324 | high |
| 7 | A GET with an operation it doesn't serve gets C0. | A0681324 | high |
