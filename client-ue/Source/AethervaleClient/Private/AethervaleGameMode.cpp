#include "AethervaleGameMode.h"

#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"

AAethervaleGameMode::AAethervaleGameMode()
{
	DefaultPawnClass = AAethervalePlayerCharacter::StaticClass();
	PlayerControllerClass = AAethervalePlayerController::StaticClass();
}
