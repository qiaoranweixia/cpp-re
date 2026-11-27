#pragma once

struct Packet;

void HandleMouse(Packet* packet);
void HandleKeyBoard(Packet* packet);
void HandleKeyText(Packet* packet);
void HandleCursor(Packet* packet);
void ReleaseInjectedInput();
