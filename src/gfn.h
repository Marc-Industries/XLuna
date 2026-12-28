#pragma once

// GeForce NOW adapter: signs in, creates a session, connects NVST signalling,
// receives the stream and ends the session. Runs on the worker thread.
void GfnRun();
