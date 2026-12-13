#pragma once
// Delay between handing samples to the default output device and hearing them, as the OS reports
// it (device + stream latency, safety offset and I/O buffer: large for Bluetooth headsets). Returns
// a negative value when the platform does not report it.
namespace tp {
double platformOutputLatency();
}
