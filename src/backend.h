#pragma once

// Selects the cloud service adapter without coupling the UI or media pipeline
// to a provider-specific implementation.
enum BackendKind {
	BACKEND_GFN,
	BACKEND_LUNA
};

// Runs the selected cloud backend on the worker thread.
void BackendRun();
const char* BackendName(BackendKind backend);
