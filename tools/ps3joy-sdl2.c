/* cc $(sdl2-config --cflags) tools/ps3joy-sdl2.c $(sdl2-config --libs) -o ps3joy-sdl2 */
#include <SDL.h>
#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
	const char *path, *existing;
	char guid[33], *mapping;
	int i;

	if (SDL_Init(SDL_INIT_JOYSTICK) < 0)
		errx(1, "%s", SDL_GetError());
	for (i = 0; i < SDL_NumJoysticks(); i++) {
		path = SDL_JoystickPathForIndex(i);
		if (path != NULL && strncmp(path, "/dev/uhid", 9) == 0 &&
		    SDL_JoystickGetDeviceVendor(i) == 0x054c &&
		    SDL_JoystickGetDeviceProduct(i) == 0x0268)
			break;
	}
	if (i == SDL_NumJoysticks())
		errx(1, "No wired Sony 054c:0268 on SDL2's BSD uhid backend");
	SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i), guid, sizeof(guid));
	SDL_Quit();
	existing = getenv("SDL_GAMECONTROLLERCONFIG");
	if (asprintf(&mapping, "%s%s%s,Sony DualShock 3,"
	    "a:b14,b:b13,x:b15,y:b12,back:b0,guide:b16,start:b3,"
	    "leftstick:b1,rightstick:b2,leftshoulder:b10,rightshoulder:b11,"
	    "dpup:b4,dpright:b5,dpdown:b6,dpleft:b7,leftx:a0,lefty:a1,"
	    "rightx:a2,righty:a5,lefttrigger:a3,righttrigger:a4,platform:FreeBSD,",
	    existing ? existing : "", existing && *existing ? "\n" : "", guid) < 0)
		err(1, "asprintf");
	if (argc == 1) {
		puts(mapping);
		return (0);
	}
	if (setenv("SDL_GAMECONTROLLERCONFIG", mapping, 1) == -1)
		err(1, "setenv");
	execvp(argv[1], argv + 1);
	err(1, "%s", argv[1]);
}
