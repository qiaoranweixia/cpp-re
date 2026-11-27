#pragma once

#include <windows.h>
#include <mmdeviceapi.h>
#include <string>
#include <vector>

std::string DeviceLabel(IMMDevice* device);
std::string ListEndpoints(EDataFlow flow);
void EnsureAudioServices();
int EnableDisabledAudioEndpoints();
void CollectCandidates(IMMDeviceEnumerator* enumerator, EDataFlow flow, int device,
	std::vector<IMMDevice*>* endpoints);
