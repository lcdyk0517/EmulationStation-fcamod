#pragma once

// A133 has no fbdev to restore. Keep the KMS file alive, without
// retaining DRM master, until the launcher returns or ES shuts down.
class KmsHandoff
{
public:
	enum Screen { Launch, Shutdown };
	KmsHandoff() = default;
	KmsHandoff(const KmsHandoff&) = delete;
	KmsHandoff& operator=(const KmsHandoff&) = delete;
	~KmsHandoff() { release(); }

#ifdef DARSOS_A133_KMS
	void show(Screen screen);
	void release();
private:
	int fd = -1;
#else
	void show(Screen) {}
	void release() {}
#endif
};
