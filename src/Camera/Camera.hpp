#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <SDL3/SDL.h>
#include <algorithm>

enum class CameraMode
{
	PERSPECTIVE,
	ISOMETRIC
};

class Camera
{
public:
	Camera(glm::vec3 position = glm::vec3(0.0f, 100.0f, 0.0f), glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f), float yaw = -90.0f, float pitch = 0.0f, SDL_Window *window = nullptr);

	void setWindow(SDL_Window *window);

	glm::mat4 getViewMatrix() const;
	glm::mat4 getProjectionMatrix(float screenWidth, float screenHeight, float farPlane) const;
	// Position remains the streaming/gameplay anchor in overview mode.
	glm::vec3 getPosition() const;
	glm::vec3 renderEye() const;
	glm::vec3 renderFront() const;
	void setPosition(const glm::vec3 &pos) { position = pos; }
	/// Set look orientation (degrees). Pitch clamped to ±89.
	void setYawPitch(float newYaw, float newPitch);
	glm::vec3 getFront() const;
	float getYaw() const { return yaw; }
	float getPitch() const { return pitch; }
	float getMovementSpeed() const;
	void setMovementSpeed(float speed) { movementSpeed = std::max(0.1f, speed); }
	float getMouseSensitivity() const { return mouseSensitivity; }
	void setMouseSensitivity(float s) { mouseSensitivity = std::max(0.01f, s); }
	float getFovYDegrees() const { return fovYDegrees; }
	void setFovYDegrees(float fov) { fovYDegrees = std::clamp(fov, 50.0f, 110.0f); }
	/// Vertical FOV the shadow cascades must cover. Stays constant while the
	/// view FOV animates, and never falls below it.
	float getShadowFovYDegrees() const { return std::max(shadowFovYDegrees, fovYDegrees); }
	void setShadowFovYDegrees(float fov) { shadowFovYDegrees = std::clamp(fov, 50.0f, 110.0f); }
	float getRollDegrees() const { return rollDegrees; }
	void setRollDegrees(float roll) { rollDegrees = std::clamp(roll, -15.0f, 15.0f); }

	void processKeyboard(double deltaTime, const bool *keys);
	void processMouseMovement(float xoffset, float yoffset, bool constrainPitch = true);

	// Isometric mode
	CameraMode getMode() const { return mode; }
	void setMode(CameraMode newMode) { mode = newMode; }
	void toggleMode();
	void addIsometricZoom(float delta);
	void setIsometricZoom(float z) { isometricZoom = std::clamp(z, 8.0f, 512.0f); }
	float getIsometricZoom() const { return isometricZoom; }

private:
	SDL_Window *window;
	glm::vec3 position;
	glm::vec3 front;
	glm::vec3 up;
	glm::vec3 right;
	glm::vec3 worldUp;

	float yaw;
	float pitch;

	float movementSpeed;
	float mouseSensitivity;
	float fovYDegrees{80.0f};
	float shadowFovYDegrees{80.0f};
	float rollDegrees{0.0f};

	// Isometric presentation constants (review §4.9 — named instead of
	// magic): the eye arm pulls the camera back by zoom * factor so the
	// focal region never clips; the fixed plane Y keeps the debug overview
	// above most terrain of the 256-block playable world.
	static constexpr float kIsometricEyeArmFactor = 4.0f;
	static constexpr float kIsometricPlaneY = 100.0f;

	// Isometric state
	CameraMode mode{CameraMode::PERSPECTIVE};
	float isometricZoom{64.0f};		// half-extent in world units
	float isometricYaw{45.0f};		// fixed horizontal rotation (degrees)
	float isometricPitch{-35.264f}; // true-isometric elevation angle (degrees)

	void updateCameraVectors();
};
