#pragma once

struct Packet;

void HandleServerPacket(Packet* packet, unsigned long long connection);
