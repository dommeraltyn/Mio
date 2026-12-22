/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_Mio_H
#define ENGINE_Mio_H

class IMio;
class IInterface;

class IInterface
{
	// friend with the Mio implementation
	friend class CMio;
	IMio *m_pMio;

protected:
	IMio *Mio() { return m_pMio; }

public:
	IInterface() :
		m_pMio(nullptr) {}
	virtual void Shutdown() {}
	virtual ~IInterface() = default;
};

#define MACRO_INTERFACE(Name) \
public: \
	static const char *InterfaceName() { return Name; } \
\
private:

// This Mio class makes the structure very flat and basically singletons.
// I'm not sure if this is a good idea but it works for now.
class IMio
{
	// hide the implementation
	virtual void RegisterInterfaceImpl(const char *pInterfaceName, IInterface *pInterface, bool Destroy) = 0;
	virtual void ReregisterInterfaceImpl(const char *pInterfaceName, IInterface *pInterface) = 0;
	virtual IInterface *RequestInterfaceImpl(const char *pInterfaceName) = 0;

public:
	static IMio *Create();
	virtual void Shutdown() = 0;
	virtual ~IMio() = default;

	// templated access to handle pointer conversions and interface names
	template<class TINTERFACE>
	void RegisterInterface(TINTERFACE *pInterface, bool Destroy = true)
	{
		RegisterInterfaceImpl(TINTERFACE::InterfaceName(), pInterface, Destroy);
	}
	template<class TINTERFACE>
	void ReregisterInterface(TINTERFACE *pInterface)
	{
		ReregisterInterfaceImpl(TINTERFACE::InterfaceName(), pInterface);
	}

	// Usage example:
	//		IMyInterface *pMyHandle = Mio()->RequestInterface<IMyInterface>()
	template<class TINTERFACE>
	TINTERFACE *RequestInterface()
	{
		return reinterpret_cast<TINTERFACE *>(RequestInterfaceImpl(TINTERFACE::InterfaceName()));
	}
};

#endif
