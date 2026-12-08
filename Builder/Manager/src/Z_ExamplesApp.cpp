#include <TomCat.h>
#define TC_APPLICATION_PRODUCT TomCat::ApplicationProduct::Hub
#include <TomCat/Core/EntryPoint.h>
#include "ExampleLayer.h"

namespace TomCat {

	class Manager : public Application
	{
	public:
		Manager()
			: Application([] {
				WindowProps props("TomCatHub", 1920, 1080, "Packages/Resources/Icons/HubLogo.ico");
				props.EditorStyling = true;
				props.FitToWorkArea = true;
				return props;
			}(), true)
		{

			PushLayer(new ExampleLayer());
		}
	};

	Application* CreateApplication(ApplicationCommandLineArgs)
	{
		return new Manager();
	}

}
