#include "Camera.hpp"

#include <cmath>

Camera::Camera(glm::vec3 position, glm::vec3 up, float yaw, float pitch, SDL_Window *window)
	: window(window), position(position), worldUp(up), yaw(yaw), pitch(pitch), movementSpeed(2.5f), mouseSensitivity(0.1f)
{
	updateCameraVectors();
}

void Camera::setWindow(SDL_Window *window)
{
	this->window = window;
}

glm::vec3 Camera::renderFront() const
{
	if (mode != CameraMode::ISOMETRIC)
		return front;
	const float az = glm::radians(isometricYaw);
	const float el = glm::radians(isometricPitch);
	return glm::normalize(glm::vec3(std::cos(az) * std::cos(el), std::sin(el), std::sin(az) * std::cos(el)));
}

glm::vec3 Camera::renderEye() const
{
	return mode == CameraMode::ISOMETRIC ? position - renderFront() * (isometricZoom * kIsometricEyeArmFactor)
										 : position;
}

glm::mat4 Camera::getViewMatrix() const
{
	if (mode == CameraMode::ISOMETRIC)
		return glm::lookAt(renderEye(), position, glm::vec3(0.f, 1.f, 0.f));
	glm::vec3 viewUp = up;
	if (std::abs(rollDegrees) > 1e-4f)
	{
		const float r = glm::radians(rollDegrees);
		viewUp = up * std::cos(r) + right * std::sin(r);
	}
	return glm::lookAt(position, position + front, viewUp);
}

glm::mat4 Camera::getProjectionMatrix(float screenWidth, float screenHeight, float farPlane) const
{
	// Aspect guard (review §4.9): a zero height (minimized window) used to
	// produce a NaN aspect and poison the projection.
	const float aspect =
		(std::isfinite(screenWidth) && std::isfinite(screenHeight) &&
		 screenWidth > 0.0f && screenHeight > 0.0f)
			? screenWidth / screenHeight
			: 1.0f;
	if (mode == CameraMode::ISOMETRIC)
	{
		float halfH = isometricZoom;
		float halfW = isometricZoom * aspect;
		// Near/far span the whole potential camera arm plus world depth
		const float arm = halfH * kIsometricEyeArmFactor;
		return glm::ortho(-halfW, halfW, -halfH, halfH, arm - farPlane, arm + farPlane);
	}
	return glm::perspective(glm::radians(fovYDegrees), aspect, 0.1f, farPlane);
}

glm::vec3 Camera::getPosition() const
{
	return this->position;
}

void Camera::setYawPitch(float newYaw, float newPitch)
{
	yaw = newYaw;
	pitch = std::clamp(newPitch, -89.0f, 89.0f);
	updateCameraVectors();
}

glm::vec3 Camera::getFront() const
{
	return this->front;
}

float Camera::getMovementSpeed() const
{
	return this->movementSpeed;
}

void Camera::processKeyboard(double deltaTime, const bool *keys)
{
	float velocity = movementSpeed * static_cast<float>(deltaTime);

	if (mode == CameraMode::ISOMETRIC)
	{
		// Derive the isometric right/forward axes from the fixed yaw only
		// (horizontal plane movement, ignoring pitch so the view doesn't tilt)
		glm::vec3 isoForward;
		isoForward.x = cos(glm::radians(isometricYaw));
		isoForward.y = 0.0f;
		isoForward.z = sin(glm::radians(isometricYaw));
		isoForward = glm::normalize(isoForward);

		glm::vec3 isoRight = glm::normalize(glm::cross(isoForward, glm::vec3(0.0f, 1.0f, 0.0f)));

		if (keys[SDL_SCANCODE_W])
			position += isoForward * velocity;
		if (keys[SDL_SCANCODE_S])
			position -= isoForward * velocity;
		if (keys[SDL_SCANCODE_A])
			position -= isoRight * velocity;
		if (keys[SDL_SCANCODE_D])
			position += isoRight * velocity;

		position.x = std::clamp(position.x, static_cast<float>(SHRT_MIN), static_cast<float>(SHRT_MAX));
		position.y = kIsometricPlaneY;
		position.z = std::clamp(position.z, static_cast<float>(SHRT_MIN), static_cast<float>(SHRT_MAX));
		return;
	}

	// Horizontal movement derives from yaw alone (review §4.9): the old
	// normalize(front.xz) produced NaN at pitch ±90° — reachable through
	// processMouseMovement(constrainPitch=false). cos²+sin²=1, so this is
	// already unit length and matches the clamped-pitch direction exactly.
	const glm::vec3 horizontal(std::cos(glm::radians(yaw)), 0.0f, std::sin(glm::radians(yaw)));
	if (keys[SDL_SCANCODE_W])
	{
		position += horizontal * velocity;
	}
	if (keys[SDL_SCANCODE_S])
	{
		position -= horizontal * velocity;
	}
	if (keys[SDL_SCANCODE_A])
	{
		position -= right * velocity;
	}
	if (keys[SDL_SCANCODE_D])
	{
		position += right * velocity;
	}
	if (keys[SDL_SCANCODE_SPACE])
	{
		position += worldUp * velocity;
	}
	if (keys[SDL_SCANCODE_LSHIFT])
	{
		position -= worldUp * velocity;
	}

	position.x = std::clamp(position.x, static_cast<float>(SHRT_MIN), static_cast<float>(SHRT_MAX));
	position.y = std::clamp(position.y, static_cast<float>(SHRT_MIN), static_cast<float>(SHRT_MAX));
	position.z = std::clamp(position.z, static_cast<float>(SHRT_MIN), static_cast<float>(SHRT_MAX));
}

void Camera::updateCameraVectors()
{
	front.x = cos(glm::radians(yaw)) * cos(glm::radians(pitch));
	front.y = sin(glm::radians(pitch));
	front.z = sin(glm::radians(yaw)) * cos(glm::radians(pitch));
	front = glm::normalize(front);

	// Degenerate-cross guard (review §4.9): at pitch ±90° front is parallel
	// to worldUp and cross(front, worldUp) is zero — normalize(0) would
	// poison right/up with NaN. Fall back to the yaw-derived horizontal
	// right axis, which is exactly the limit of the regular formula.
	glm::vec3 crossRight = glm::cross(front, worldUp);
	if (glm::dot(crossRight, crossRight) < 1e-12f)
		crossRight = glm::vec3(-std::sin(glm::radians(yaw)), 0.0f, std::cos(glm::radians(yaw)));
	right = glm::normalize(crossRight);
	up = glm::normalize(glm::cross(right, front));
}

void Camera::processMouseMovement(float xoffset, float yoffset, bool constrainPitch)
{
	// Mouse look is disabled in isometric mode
	if (mode == CameraMode::ISOMETRIC)
		return;

	xoffset *= mouseSensitivity;
	yoffset *= mouseSensitivity;

	yaw += xoffset;
	pitch -= yoffset;

	if (constrainPitch)
	{
		if (pitch > 89.0f)
			pitch = 89.0f;
		else if (pitch < -89.0f)
			pitch = -89.0f;
	}

	updateCameraVectors();
}

void Camera::toggleMode()
{
	mode = (mode == CameraMode::PERSPECTIVE) ? CameraMode::ISOMETRIC : CameraMode::PERSPECTIVE;
}

void Camera::addIsometricZoom(float delta)
{
	isometricZoom = std::clamp(isometricZoom - delta, 8.0f, 512.0f);
}
