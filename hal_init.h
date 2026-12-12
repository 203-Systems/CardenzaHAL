#pragma once

// CardenzaHAL::Init and what it reports (cardenzaHAL.cpp). cardenzaHAL.h includes it with every driver's header;
// the HAL's own code that needs only the report (the development channel's INFO, usb/dev.cpp) includes it alone.
namespace CardenzaHAL {

struct InitReport {
	bool system = false;
	bool keyboard = false;
	bool audio = false; // I2S configured and codec initialized successfully.
	bool display = false;
	bool storage = false;
	bool ir = false;
	bool overall = false;
};

bool Init();
const InitReport& LastInitReport();
}  // namespace CardenzaHAL
