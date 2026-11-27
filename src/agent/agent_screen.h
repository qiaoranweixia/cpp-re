#pragma once

struct Packet;

void ApplyScreenControls(Packet* packet);
void HandleScreen(Packet* packet);
void ResetScreenSession();
