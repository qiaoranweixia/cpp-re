#pragma once

struct Packet;

void HandleFileDownload(Packet* packet);
void HandleFileUploadBegin(Packet* packet);
void HandleFileData(Packet* packet);
void HandleFileEnd(Packet* packet);
void ResetFileUploads();
