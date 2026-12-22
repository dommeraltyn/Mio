#include "backend_opengl.h"

#include <base/detect.h>
#include <base/log.h>
#include <base/system.h>

#include <engine/client/backend_sdl.h>
#include <engine/graphics.h>

#if defined(BACKEND_AS_OPENGL_ES) || !defined(CONF_BACKEND_OPENGL_ES)

#include <engine/client/backend/glsl_shader_compiler.h>
#include <engine/client/backend/opengl/opengl_sl.h>
#include <engine/client/backend/opengl/opengl_sl_program.h>
#include <engine/client/blocklist_driver.h>
#include <engine/gfx/image_manipulation.h>

#ifndef BACKEND_AS_OPENGL_ES
#include <GL/glew.h>
#else
#include <GLES3/gl3.h>
#define GL_TEXTURE_2D_ARRAY_EXT GL_TEXTURE_2D_ARRAY
// GLES doesn't support GL_QUADS, but the code is also never executed
#define GL_QUADS GL_TRIANGLES
#ifndef CONF_BACKEND_OPENGL_ES3
#include <GLES/gl.h>
#define glOrtho glOrthof
#else
#define BACKEND_GL_MODERN_API 1
#endif
#endif

// ------------ CCommandProcessorFragment_OpenGL
void CCommandProcessorFragment_OpenGL::Cmd_Update_Viewport(const CCommandBuffer::SCommand_Update_Viewport *pCommand)
{
	if(pCommand->m_ByResize)
	{
		m_CanvasWidth = (uint32_t)pCommand->m_Width;
		m_CanvasHeight = (uint32_t)pCommand->m_Height;
	}
	glViewport(pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height);
}

size_t CCommandProcessorFragment_OpenGL::GLFormatToPixelSize(int GLFormat)
{
	switch(GLFormat)
	{
	case GL_RGBA: return 4;
	case GL_RGB: return 3;
	case GL_RED: return 1;
	case GL_ALPHA: return 1;
	default: return 4;
	}
}

bool CCommandProcessorFragment_OpenGL::IsTexturedState(const CCommandBuffer::SState &State)
{
	return State.m_Texture >= 0 && State.m_Texture < (int)m_vTextures.size();
}

void CCommandProcessorFragment_OpenGL::SetState(const CCommandBuffer::SState &State, bool Use2DArrayTextures)
{
#ifndef BACKEND_GL_MODERN_API
	// blend
	switch(State.m_BlendMode)
	{
	case EBlendMode::NONE:
		glDisable(GL_BLEND);
		break;
	case EBlendMode::ALPHA:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		break;
	case EBlendMode::ADDITIVE:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		break;
	default:
		dbg_assert_failed("Invalid blend mode: %d", (int)State.m_BlendMode);
	};
	m_LastBlendMode = State.m_BlendMode;

	// clip
	if(State.m_ClipEnable)
	{
		glScissor(State.m_ClipX, State.m_ClipY, State.m_ClipW, State.m_ClipH);
		glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	else if(m_LastClipEnable)
	{
		// Don't disable it always
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}

	glDisable(GL_TEXTURE_2D);
	if(!m_HasShaders)
	{
		if(m_Has3DTextures)
			glDisable(GL_TEXTURE_3D);
		if(m_Has2DArrayTextures)
		{
			glDisable(m_2DArrayTarget);
		}
	}

	if(m_HasShaders && IsNewApi())
	{
		glBindSampler(0, 0);
	}

	// texture
	if(IsTexturedState(State))
	{
		if(!Use2DArrayTextures)
		{
			glEnable(GL_TEXTURE_2D);
			glBindTexture(GL_TEXTURE_2D, m_vTextures[State.m_Texture].m_Tex);

			if(m_vTextures[State.m_Texture].m_LastWrapMode != State.m_WrapMode)
			{
				switch(State.m_WrapMode)
				{
				case EWrapMode::REPEAT:
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
					break;
				case EWrapMode::CLAMP:
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
					break;
				default:
					dbg_assert_failed("Invalid wrap mode: %d", (int)State.m_WrapMode);
				};
				m_vTextures[State.m_Texture].m_LastWrapMode = State.m_WrapMode;
			}
		}
		else if(m_Has2DArrayTextures)
		{
			if(!m_HasShaders)
				glEnable(m_2DArrayTarget);
			glBindTexture(m_2DArrayTarget, m_vTextures[State.m_Texture].m_Tex2DArray);
		}
		else if(m_Has3DTextures)
		{
			if(!m_HasShaders)
				glEnable(GL_TEXTURE_3D);
			glBindTexture(GL_TEXTURE_3D, m_vTextures[State.m_Texture].m_Tex2DArray);
		}
		else
		{
			dbg_assert_failed("Should have either 2D, 3D or no texture array support");
		}
	}

	// screen mapping
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(State.m_ScreenTL.x, State.m_ScreenBR.x, State.m_ScreenBR.y, State.m_ScreenTL.y, -10.0f, 10.f);
#endif
}

static void ParseVersionString(EBackendType BackendType, const char *pStr, int &VersionMajor, int &VersionMinor, int &VersionPatch)
{
	if(pStr)
	{
		// if backend is GLES, it starts with "OpenGL ES " or OpenGL ES-CM for older contexts, rest is the same
		if(BackendType == BACKEND_TYPE_OPENGL_ES)
		{
			int StrLenGLES = str_length("OpenGL ES ");
			int StrLenGLESCM = str_length("OpenGL ES-CM ");
			if(str_comp_num(pStr, "OpenGL ES ", StrLenGLES) == 0)
				pStr += StrLenGLES;
			else if(str_comp_num(pStr, "OpenGL ES-CM ", StrLenGLESCM) == 0)
				pStr += StrLenGLESCM;
		}

		char aCurNumberStr[32];
		size_t CurNumberStrLen = 0;
		size_t TotalNumbersPassed = 0;
		int aNumbers[3] = {0};
		bool LastWasNumber = false;
		while(*pStr && TotalNumbersPassed < 3)
		{
			if(str_isnum(*pStr))
			{
				aCurNumberStr[CurNumberStrLen++] = (char)*pStr;
				LastWasNumber = true;
			}
			else if(LastWasNumber && (*pStr == '.' || *pStr == ' '))
			{
				if(CurNumberStrLen > 0)
				{
					aCurNumberStr[CurNumberStrLen] = 0;
					aNumbers[TotalNumbersPassed++] = str_toint(aCurNumberStr);
					CurNumberStrLen = 0;
				}

				LastWasNumber = false;

				if(*pStr != '.')
					break;
			}
			else
			{
				break;
			}

			++pStr;
		}

		VersionMajor = aNumbers[0];
		VersionMinor = aNumbers[1];
		VersionPatch = aNumbers[2];
	}
}

#ifndef BACKEND_AS_OPENGL_ES
static LEVEL GetLogSeverity(GLenum Severity)
{
	switch(Severity)
	{
	case GL_DEBUG_SEVERITY_HIGH: return LEVEL_ERROR;
	case GL_DEBUG_SEVERITY_MEDIUM: return LEVEL_WARN;
	case GL_DEBUG_SEVERITY_LOW: return LEVEL_INFO;
	case GL_DEBUG_SEVERITY_NOTIFICATION: return LEVEL_DEBUG;
	default: dbg_assert_failed("Severity invalid: %d", (int)Severity);
	}
}

static const char *GetErrorName(GLenum Type)
{
	switch(Type)
	{
	case GL_DEBUG_TYPE_ERROR: return "ERROR";
	case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR: return "DEPRECATED BEHAVIOR";
	case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR: return "UNDEFINED BEHAVIOR";
	case GL_DEBUG_TYPE_PORTABILITY: return "PORTABILITY";
	case GL_DEBUG_TYPE_PERFORMANCE: return "PERFORMANCE";
	case GL_DEBUG_TYPE_OTHER: return "OTHER";
	case GL_DEBUG_TYPE_MARKER: return "MARKER";
	case GL_DEBUG_TYPE_PUSH_GROUP: return "PUSH_GROUP";
	case GL_DEBUG_TYPE_POP_GROUP: return "POP_GROUP";
	default: return "UNKNOWN";
	}
}

static const char *GetSeverityString(GLenum Severity)
{
	switch(Severity)
	{
	// All OpenGL Errors, shader compilation/linking errors, or highly-dangerous undefined behavior
	case GL_DEBUG_SEVERITY_HIGH: return "high";
	// Major performance warnings, shader compilation/linking warnings, or the use of deprecated functionality
	case GL_DEBUG_SEVERITY_MEDIUM: return "medium";
	// Redundant state change performance warning, or unimportant undefined behavior
	case GL_DEBUG_SEVERITY_LOW: return "low";
	// Anything that isn't an error or performance issue.
	case GL_DEBUG_SEVERITY_NOTIFICATION: return "notification";
	default: dbg_assert_failed("Severity invalid: %d", (int)Severity);
	}
}

static void GLAPIENTRY
GfxOpenGLMessageCallback(GLenum Source,
	GLenum Type,
	GLuint Id,
	GLenum Severity,
	GLsizei Length,
	const GLchar *pMsg,
	const void *pUserParam)
{
	log_log(GetLogSeverity(Severity), "gfx/opengl", "[%s] (importance: %s) %s", GetErrorName(Type), GetSeverityString(Severity), pMsg);
}
#endif

bool CCommandProcessorFragment_OpenGL::GetPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData)
{
	if(m_CanvasWidth == 0 || m_CanvasHeight == 0)
	{
		return false;
	}
	else
	{
		Width = m_CanvasWidth;
		Height = m_CanvasHeight;
		Format = CImageInfo::FORMAT_RGBA;
		vDstData.resize((size_t)Width * (Height + 1) * 4); // +1 for flipping image
		glReadBuffer(GL_FRONT);
		GLint Alignment;
		glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, m_CanvasWidth, m_CanvasHeight, GL_RGBA, GL_UNSIGNED_BYTE, vDstData.data());
		glPixelStorei(GL_PACK_ALIGNMENT, Alignment);

		uint8_t *pTempRow = vDstData.data() + Width * Height * 4;
		for(uint32_t Y = 0; Y < Height / 2; ++Y)
		{
			mem_copy(pTempRow, vDstData.data() + Y * Width * 4, Width * 4);
			mem_copy(vDstData.data() + Y * Width * 4, vDstData.data() + ((Height - Y) - 1) * Width * 4, Width * 4);
			mem_copy(vDstData.data() + ((Height - Y) - 1) * Width * 4, pTempRow, Width * 4);
		}

		return true;
	}
}

bool CCommandProcessorFragment_OpenGL::InitOpenGL(const SCommand_Init *pCommand)
{
	m_IsOpenGLES = pCommand->m_RequestedBackend == BACKEND_TYPE_OPENGL_ES;

	*pCommand->m_pReadPresentedImageDataFunc = [this](uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) {
		return GetPresentedImageData(Width, Height, Format, vDstData);
	};

	const char *pVendorString = (const char *)glGetString(GL_VENDOR);
	log_info("gfx/opengl", "Vendor string: %s", pVendorString);

	// check what this context can do
	const char *pVersionString = (const char *)glGetString(GL_VERSION);
	log_info("gfx/opengl", "Version string: %s", pVersionString);

	const char *pRendererString = (const char *)glGetString(GL_RENDERER);

	str_copy(pCommand->m_pVendorString, pVendorString, GPU_INFO_STRING_SIZE);
	str_copy(pCommand->m_pVersionString, pVersionString, GPU_INFO_STRING_SIZE);
	str_copy(pCommand->m_pRendererString, pRendererString, GPU_INFO_STRING_SIZE);

	// parse version string
	ParseVersionString(pCommand->m_RequestedBackend, pVersionString, pCommand->m_pCapabilities->m_ContextMajor, pCommand->m_pCapabilities->m_ContextMinor, pCommand->m_pCapabilities->m_ContextPatch);

	*pCommand->m_pInitError = 0;

	int BlocklistMajor = -1, BlocklistMinor = -1, BlocklistPatch = -1;
	bool RequiresWarning = false;
	const char *pErrString = ParseBlocklistDriverVersions(pVendorString, pVersionString, BlocklistMajor, BlocklistMinor, BlocklistPatch, RequiresWarning);
	// if the driver is buggy, and the requested GL version is the default, fallback
	if(pErrString != NULL && pCommand->m_RequestedMajor == 3 && pCommand->m_RequestedMinor == 0 && pCommand->m_RequestedPatch == 0)
	{
		// if not already in the error state, set the GL version
		if(g_Config.m_GfxDriverIsBlocked == 0)
		{
			// fallback to known good GL version
			pCommand->m_pCapabilities->m_ContextMajor = BlocklistMajor;
			pCommand->m_pCapabilities->m_ContextMinor = BlocklistMinor;
			pCommand->m_pCapabilities->m_ContextPatch = BlocklistPatch;

			// set backend error string
			if(RequiresWarning)
				*pCommand->m_pErrStringPtr = pErrString;
			*pCommand->m_pInitError = -2;

			g_Config.m_GfxDriverIsBlocked = 1;
		}
	}
	// if the driver was in a blocked error state, but is not anymore, reset all config variables
	else if(pErrString == NULL && g_Config.m_GfxDriverIsBlocked == 1)
	{
		pCommand->m_pCapabilities->m_ContextMajor = 3;
		pCommand->m_pCapabilities->m_ContextMinor = 0;
		pCommand->m_pCapabilities->m_ContextPatch = 0;

		// tell the caller to reinitialize the context
		*pCommand->m_pInitError = -2;

		g_Config.m_GfxDriverIsBlocked = 0;
	}

	int MajorV = pCommand->m_pCapabilities->m_ContextMajor;

	if(pCommand->m_RequestedBackend == BACKEND_TYPE_OPENGL)
	{
#ifndef BACKEND_AS_OPENGL_ES
		int MinorV = pCommand->m_pCapabilities->m_ContextMinor;
		if(*pCommand->m_pInitError == 0)
		{
			if(MajorV < pCommand->m_RequestedMajor)
			{
				*pCommand->m_pInitError = -2;
			}
			else if(MajorV == pCommand->m_RequestedMajor)
			{
				if(MinorV < pCommand->m_RequestedMinor)
				{
					*pCommand->m_pInitError = -2;
				}
				else if(MinorV == pCommand->m_RequestedMinor)
				{
					int PatchV = pCommand->m_pCapabilities->m_ContextPatch;
					if(PatchV < pCommand->m_RequestedPatch)
					{
						*pCommand->m_pInitError = -2;
					}
				}
			}
		}

		if(*pCommand->m_pInitError == 0)
		{
			MajorV = pCommand->m_RequestedMajor;
			MinorV = pCommand->m_RequestedMinor;

			pCommand->m_pCapabilities->m_2DArrayTexturesAsExtension = false;
			pCommand->m_pCapabilities->m_NPOTTextures = true;
			pCommand->m_pCapabilities->m_TrianglesAsQuads = false;

			if(MajorV >= 4 || (MajorV == 3 && MinorV == 3))
			{
				pCommand->m_pCapabilities->m_TileBuffering = true;
				pCommand->m_pCapabilities->m_QuadBuffering = true;
				pCommand->m_pCapabilities->m_TextBuffering = true;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = true;
				pCommand->m_pCapabilities->m_ShaderSupport = true;

				pCommand->m_pCapabilities->m_MipMapping = true;
				pCommand->m_pCapabilities->m_3DTextures = true;
				pCommand->m_pCapabilities->m_2DArrayTextures = true;

				pCommand->m_pCapabilities->m_TrianglesAsQuads = true;
			}
			else if(MajorV == 3)
			{
				pCommand->m_pCapabilities->m_MipMapping = true;
				// check for context native 2D array texture size
				pCommand->m_pCapabilities->m_3DTextures = false;
				pCommand->m_pCapabilities->m_2DArrayTextures = false;
				pCommand->m_pCapabilities->m_ShaderSupport = true;

				int TextureLayers = 0;
				glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &TextureLayers);
				if(TextureLayers >= 256)
				{
					pCommand->m_pCapabilities->m_2DArrayTextures = true;
				}

				int Texture3DSize = 0;
				glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &Texture3DSize);
				if(Texture3DSize >= 256)
				{
					pCommand->m_pCapabilities->m_3DTextures = true;
				}

				if(!pCommand->m_pCapabilities->m_3DTextures && !pCommand->m_pCapabilities->m_2DArrayTextures)
				{
					*pCommand->m_pInitError = -2;
					pCommand->m_pCapabilities->m_ContextMajor = 1;
					pCommand->m_pCapabilities->m_ContextMinor = 5;
					pCommand->m_pCapabilities->m_ContextPatch = 0;
				}

				pCommand->m_pCapabilities->m_TileBuffering = pCommand->m_pCapabilities->m_2DArrayTextures;
				pCommand->m_pCapabilities->m_QuadBuffering = false;
				pCommand->m_pCapabilities->m_TextBuffering = false;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = false;
			}
			else if(MajorV == 2)
			{
				pCommand->m_pCapabilities->m_MipMapping = true;
				// check for context extension: 2D array texture and its max size
				pCommand->m_pCapabilities->m_3DTextures = false;
				pCommand->m_pCapabilities->m_2DArrayTextures = false;

				pCommand->m_pCapabilities->m_ShaderSupport = false;

				int Texture3DSize = 0;
				glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &Texture3DSize);
				if(Texture3DSize >= 256)
				{
					pCommand->m_pCapabilities->m_3DTextures = true;
				}

				pCommand->m_pCapabilities->m_TileBuffering = false;
				pCommand->m_pCapabilities->m_QuadBuffering = false;
				pCommand->m_pCapabilities->m_TextBuffering = false;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = false;

				pCommand->m_pCapabilities->m_NPOTTextures = GLEW_ARB_texture_non_power_of_two || pCommand->m_GlewMajor > 2;

				if(!pCommand->m_pCapabilities->m_NPOTTextures || (!pCommand->m_pCapabilities->m_3DTextures && !pCommand->m_pCapabilities->m_2DArrayTextures))
				{
					*pCommand->m_pInitError = -2;
					pCommand->m_pCapabilities->m_ContextMajor = 1;
					pCommand->m_pCapabilities->m_ContextMinor = 5;
					pCommand->m_pCapabilities->m_ContextPatch = 0;
				}
			}
			else if(MajorV < 2)
			{
				pCommand->m_pCapabilities->m_TileBuffering = false;
				pCommand->m_pCapabilities->m_QuadBuffering = false;
				pCommand->m_pCapabilities->m_TextBuffering = false;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = false;
				pCommand->m_pCapabilities->m_ShaderSupport = false;

				pCommand->m_pCapabilities->m_MipMapping = false;
				pCommand->m_pCapabilities->m_3DTextures = false;
				pCommand->m_pCapabilities->m_2DArrayTextures = false;
				pCommand->m_pCapabilities->m_NPOTTextures = false;
			}
		}
#endif
	}
	else if(pCommand->m_RequestedBackend == BACKEND_TYPE_OPENGL_ES)
	{
		if(MajorV < 3)
		{
			pCommand->m_pCapabilities->m_TileBuffering = false;
			pCommand->m_pCapabilities->m_QuadBuffering = false;
			pCommand->m_pCapabilities->m_TextBuffering = false;
			pCommand->m_pCapabilities->m_QuadContainerBuffering = false;
			pCommand->m_pCapabilities->m_ShaderSupport = false;

			pCommand->m_pCapabilities->m_MipMapping = false;
			pCommand->m_pCapabilities->m_3DTextures = false;
			pCommand->m_pCapabilities->m_2DArrayTextures = false;
			pCommand->m_pCapabilities->m_NPOTTextures = false;

			pCommand->m_pCapabilities->m_TrianglesAsQuads = false;
		}
		else
		{
			pCommand->m_pCapabilities->m_TileBuffering = true;
			pCommand->m_pCapabilities->m_QuadBuffering = true;
			pCommand->m_pCapabilities->m_TextBuffering = true;
			pCommand->m_pCapabilities->m_QuadContainerBuffering = true;
			pCommand->m_pCapabilities->m_ShaderSupport = true;

			pCommand->m_pCapabilities->m_MipMapping = true;
			pCommand->m_pCapabilities->m_3DTextures = true;
			pCommand->m_pCapabilities->m_2DArrayTextures = true;
			pCommand->m_pCapabilities->m_NPOTTextures = true;

			pCommand->m_pCapabilities->m_TrianglesAsQuads = true;
		}
	}

	if(*pCommand->m_pInitError != -2)
	{
		// set some default settings
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable(GL_CULL_FACE);
		glDisable(GL_DEPTH_TEST);

#ifndef BACKEND_GL_MODERN_API
		if(!IsNewApi())
		{
			glAlphaFunc(GL_GREATER, 0);
			glEnable(GL_ALPHA_TEST);
		}
#endif

		glDepthMask(0);

#ifndef BACKEND_AS_OPENGL_ES
		if(g_Config.m_DbgGfx != DEBUG_GFX_MODE_NONE)
		{
			if(GLEW_KHR_debug || GLEW_ARB_debug_output)
			{
				// During init, enable debug output
				if(GLEW_KHR_debug)
				{
					glEnable(GL_DEBUG_OUTPUT);
					glDebugMessageCallback((GLDEBUGPROC)GfxOpenGLMessageCallback, 0);
				}
				else if(GLEW_ARB_debug_output)
				{
					glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS_ARB);
					glDebugMessageCallbackARB((GLDEBUGPROC)GfxOpenGLMessageCallback, 0);
				}
				log_info("gfx/opengl", "Enabled OpenGL debug mode");
			}
			else
			{
				log_warn("gfx/opengl", "Requested OpenGL debug mode, but the driver does not support the required extension");
			}
		}
#endif

		return true;
	}
	else
		return false;
}

bool CCommandProcessorFragment_OpenGL::Cmd_Init(const SCommand_Init *pCommand)
{
	if(!InitOpenGL(pCommand))
		return false;

	m_pTextureMemoryUsage = pCommand->m_pTextureMemoryUsage;
	m_pTextureMemoryUsage->store(0, std::memory_order_relaxed);
	m_MaxTexSize = -1;

	m_OpenGLTextureLodBIAS = 0;

	m_Has2DArrayTextures = pCommand->m_pCapabilities->m_2DArrayTextures;
	if(pCommand->m_pCapabilities->m_2DArrayTexturesAsExtension)
	{
		m_Has2DArrayTexturesAsExtension = true;
		m_2DArrayTarget = GL_TEXTURE_2D_ARRAY_EXT;
	}
	else
	{
		m_Has2DArrayTexturesAsExtension = false;
		m_2DArrayTarget = GL_TEXTURE_2D_ARRAY;
	}

	m_Has3DTextures = pCommand->m_pCapabilities->m_3DTextures;
	m_HasMipMaps = pCommand->m_pCapabilities->m_MipMapping;
	m_HasNPOTTextures = pCommand->m_pCapabilities->m_NPOTTextures;

	m_LastBlendMode = EBlendMode::ALPHA;
	m_LastClipEnable = false;

	LegacyBackdropInit();

	return true;
}

void CCommandProcessorFragment_OpenGL::TextureUpdate(int Slot, int X, int Y, int Width, int Height, int GLFormat, uint8_t *pTexData)
{
	glBindTexture(GL_TEXTURE_2D, m_vTextures[Slot].m_Tex);

	if(!m_HasNPOTTextures)
	{
		float ResizeW = m_vTextures[Slot].m_ResizeWidth;
		float ResizeH = m_vTextures[Slot].m_ResizeHeight;
		if(ResizeW > 0 && ResizeH > 0)
		{
			int ResizedW = (int)(Width * ResizeW);
			int ResizedH = (int)(Height * ResizeH);

			uint8_t *pTmpData = ResizeImage(pTexData, Width, Height, ResizedW, ResizedH, GLFormatToPixelSize(GLFormat));
			free(pTexData);
			pTexData = pTmpData;

			Width = ResizedW;
			Height = ResizedH;
		}
	}

	if(m_vTextures[Slot].m_RescaleCount > 0)
	{
		int OldWidth = Width;
		int OldHeight = Height;
		for(int i = 0; i < m_vTextures[Slot].m_RescaleCount; ++i)
		{
			Width >>= 1;
			Height >>= 1;

			X /= 2;
			Y /= 2;
		}

		uint8_t *pTmpData = ResizeImage(pTexData, OldWidth, OldHeight, Width, Height, GLFormatToPixelSize(GLFormat));
		free(pTexData);
		pTexData = pTmpData;
	}

	glTexSubImage2D(GL_TEXTURE_2D, 0, X, Y, Width, Height, GLFormat, GL_UNSIGNED_BYTE, pTexData);
	free(pTexData);
}

void CCommandProcessorFragment_OpenGL::DestroyTexture(int Slot)
{
	m_pTextureMemoryUsage->store(m_pTextureMemoryUsage->load(std::memory_order_relaxed) - m_vTextures[Slot].m_MemSize, std::memory_order_relaxed);

	if(m_vTextures[Slot].m_Tex != 0)
	{
		glDeleteTextures(1, &m_vTextures[Slot].m_Tex);
	}

	if(m_vTextures[Slot].m_Tex2DArray != 0)
	{
		glDeleteTextures(1, &m_vTextures[Slot].m_Tex2DArray);
	}

	if(IsNewApi())
	{
		if(m_vTextures[Slot].m_Sampler != 0)
		{
			glDeleteSamplers(1, &m_vTextures[Slot].m_Sampler);
		}
		if(m_vTextures[Slot].m_Sampler2DArray != 0)
		{
			glDeleteSamplers(1, &m_vTextures[Slot].m_Sampler2DArray);
		}
	}

	m_vTextures[Slot].m_Tex = 0;
	m_vTextures[Slot].m_Sampler = 0;
	m_vTextures[Slot].m_Tex2DArray = 0;
	m_vTextures[Slot].m_Sampler2DArray = 0;
	m_vTextures[Slot].m_LastWrapMode = EWrapMode::REPEAT;
}

void CCommandProcessorFragment_OpenGL::Cmd_Texture_Destroy(const CCommandBuffer::SCommand_Texture_Destroy *pCommand)
{
	DestroyTexture(pCommand->m_Slot);
}

void CCommandProcessorFragment_OpenGL::TextureCreate(int Slot, int Width, int Height, int GLFormat, int GLStoreFormat, int Flags, uint8_t *pTexData)
{
#ifndef BACKEND_GL_MODERN_API

	if(m_MaxTexSize == -1)
	{
		// fix the alignment to allow even 1byte changes, e.g. for alpha components
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m_MaxTexSize);
	}

	while(Slot >= (int)m_vTextures.size())
		m_vTextures.resize(m_vTextures.size() * 2);

	m_vTextures[Slot].m_ResizeWidth = -1.f;
	m_vTextures[Slot].m_ResizeHeight = -1.f;

	if(!m_HasNPOTTextures)
	{
		int PowerOfTwoWidth = HighestBit(Width);
		int PowerOfTwoHeight = HighestBit(Height);
		if(Width != PowerOfTwoWidth || Height != PowerOfTwoHeight)
		{
			uint8_t *pTmpData = ResizeImage(pTexData, Width, Height, PowerOfTwoWidth, PowerOfTwoHeight, GLFormatToPixelSize(GLFormat));
			free(pTexData);
			pTexData = pTmpData;

			m_vTextures[Slot].m_ResizeWidth = (float)PowerOfTwoWidth / (float)Width;
			m_vTextures[Slot].m_ResizeHeight = (float)PowerOfTwoHeight / (float)Height;

			Width = PowerOfTwoWidth;
			Height = PowerOfTwoHeight;
		}
	}

	int RescaleCount = 0;
	if(GLFormat == GL_RGBA)
	{
		int OldWidth = Width;
		int OldHeight = Height;
		bool NeedsResize = false;

		if(Width > m_MaxTexSize || Height > m_MaxTexSize)
		{
			do
			{
				Width >>= 1;
				Height >>= 1;
				++RescaleCount;
			} while(Width > m_MaxTexSize || Height > m_MaxTexSize);
			NeedsResize = true;
		}

		if(NeedsResize)
		{
			uint8_t *pTmpData = ResizeImage(pTexData, OldWidth, OldHeight, Width, Height, GLFormatToPixelSize(GLFormat));
			free(pTexData);
			pTexData = pTmpData;
		}
	}
	m_vTextures[Slot].m_Width = Width;
	m_vTextures[Slot].m_Height = Height;
	m_vTextures[Slot].m_RescaleCount = RescaleCount;

	const size_t PixelSize = GLFormatToPixelSize(GLFormat);

	if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
	{
		glGenTextures(1, &m_vTextures[Slot].m_Tex);
		glBindTexture(GL_TEXTURE_2D, m_vTextures[Slot].m_Tex);
	}

	if(Flags & TextureFlag::NO_MIPMAPS || !m_HasMipMaps)
	{
		if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexImage2D(GL_TEXTURE_2D, 0, GLStoreFormat, Width, Height, 0, GLFormat, GL_UNSIGNED_BYTE, pTexData);
		}
	}
	else
	{
		if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);

#ifndef BACKEND_AS_OPENGL_ES
			if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
				glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

			glTexImage2D(GL_TEXTURE_2D, 0, GLStoreFormat, Width, Height, 0, GLFormat, GL_UNSIGNED_BYTE, pTexData);
		}

		int Flag2DArrayTexture = TextureFlag::TO_2D_ARRAY_TEXTURE;
		int Flag3DTexture = TextureFlag::TO_3D_TEXTURE;
		if((Flags & (Flag2DArrayTexture | Flag3DTexture)) != 0)
		{
			bool Is3DTexture = (Flags & Flag3DTexture) != 0;

			glGenTextures(1, &m_vTextures[Slot].m_Tex2DArray);

			GLenum Target = GL_TEXTURE_3D;

			if(Is3DTexture)
			{
				Target = GL_TEXTURE_3D;
			}
			else
			{
				Target = m_2DArrayTarget;
			}

			glBindTexture(Target, m_vTextures[Slot].m_Tex2DArray);

			if(IsNewApi())
			{
				glGenSamplers(1, &m_vTextures[Slot].m_Sampler2DArray);
				glBindSampler(0, m_vTextures[Slot].m_Sampler2DArray);
			}

			glTexParameteri(Target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			if(Is3DTexture)
			{
				glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				if(IsNewApi())
					glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			}
			else
			{
				glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
				glTexParameteri(Target, GL_GENERATE_MIPMAP, GL_TRUE);
				if(IsNewApi())
					glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			}

			glTexParameteri(Target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(Target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glTexParameteri(Target, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

#ifndef BACKEND_AS_OPENGL_ES
			if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
				glTexParameterf(Target, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

			if(IsNewApi())
			{
				glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

#ifndef BACKEND_AS_OPENGL_ES
				if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
					glSamplerParameterf(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

				glBindSampler(0, 0);
			}

			uint8_t *pImageData3D = static_cast<uint8_t *>(malloc((size_t)Width * Height * PixelSize));
			int Image3DWidth, Image3DHeight;

			int ConvertWidth = Width;
			int ConvertHeight = Height;

			if(ConvertWidth == 0 || (ConvertWidth % 16) != 0 || ConvertHeight == 0 || (ConvertHeight % 16) != 0)
			{
				int NewWidth = maximum<int>(HighestBit(ConvertWidth), 16);
				int NewHeight = maximum<int>(HighestBit(ConvertHeight), 16);
				uint8_t *pNewTexData = ResizeImage(pTexData, ConvertWidth, ConvertHeight, NewWidth, NewHeight, GLFormatToPixelSize(GLFormat));
				log_debug("gfx/opengl", "3D/2D array texture was resized");

				ConvertWidth = NewWidth;
				ConvertHeight = NewHeight;

				free(pTexData);
				pTexData = pNewTexData;
			}

			if(Texture2DTo3D(pTexData, ConvertWidth, ConvertHeight, PixelSize, 16, 16, pImageData3D, Image3DWidth, Image3DHeight))
			{
				glTexImage3D(Target, 0, GLStoreFormat, Image3DWidth, Image3DHeight, 256, 0, GLFormat, GL_UNSIGNED_BYTE, pImageData3D);
			}

			free(pImageData3D);
		}
	}

	// This is the initial value for the wrap modes
	m_vTextures[Slot].m_LastWrapMode = EWrapMode::REPEAT;

	// calculate memory usage
	m_vTextures[Slot].m_MemSize = (size_t)Width * Height * PixelSize;
	while(Width > 2 && Height > 2)
	{
		Width >>= 1;
		Height >>= 1;
		m_vTextures[Slot].m_MemSize += (size_t)Width * Height * PixelSize;
	}
	m_pTextureMemoryUsage->store(m_pTextureMemoryUsage->load(std::memory_order_relaxed) + m_vTextures[Slot].m_MemSize, std::memory_order_relaxed);

	free(pTexData);
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand)
{
	TextureCreate(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, GL_RGBA, GL_RGBA, pCommand->m_Flags, pCommand->m_pData);
}

void CCommandProcessorFragment_OpenGL::Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand)
{
	TextureUpdate(pCommand->m_Slot, pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height, GL_ALPHA, pCommand->m_pData);
}

void CCommandProcessorFragment_OpenGL::Cmd_TextTextures_Destroy(const CCommandBuffer::SCommand_TextTextures_Destroy *pCommand)
{
	DestroyTexture(pCommand->m_Slot);
	DestroyTexture(pCommand->m_SlotOutline);
}

void CCommandProcessorFragment_OpenGL::Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand)
{
	TextureCreate(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, GL_ALPHA, GL_ALPHA, TextureFlag::NO_MIPMAPS, pCommand->m_pTextData);
	TextureCreate(pCommand->m_SlotOutline, pCommand->m_Width, pCommand->m_Height, GL_ALPHA, GL_ALPHA, TextureFlag::NO_MIPMAPS, pCommand->m_pTextOutlineData);
}

void CCommandProcessorFragment_OpenGL::Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand)
{
	// if clip is still active, force disable it for clearing, enable it again afterwards
	bool ClipWasEnabled = m_LastClipEnable;
	if(ClipWasEnabled)
	{
		glDisable(GL_SCISSOR_TEST);
	}
	glClearColor(pCommand->m_Color.r, pCommand->m_Color.g, pCommand->m_Color.b, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	if(ClipWasEnabled)
	{
		glEnable(GL_SCISSOR_TEST);
	}
}

#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
// The compatibility renderer shades a small UV mesh instead of drawing rigid
// bands. Texture alpha still clips the material to the original sprite.
static void LegacySurfaceGlint(const CCommandBuffer::SCommand_Render *pCommand)
{
	const auto Glint = pCommand->m_State.m_Glint;
	if(Glint.x < 0 || pCommand->m_State.m_Texture < 0 || pCommand->m_PrimType == EPrimitiveType::LINES)
		return;
	struct SPoint
	{
		vec2 Pos, UV;
		vec3 Tint;
		float Alpha;
	};
	const auto Fract = [](float V) { return V - std::floor(V); };
	const auto Smooth = [](float A, float B, float V) {
		const float F = std::clamp((V - A) / (B - A), 0.f, 1.f);
		return F * F * (3 - 2 * F);
	};
	const auto Hash = [&](vec2 P) {
		vec3 H(Fract(P.x * .1031f), Fract(P.y * .1031f), Fract(P.x * .1031f));
		const float D = dot(H, vec3(H.y + 33.33f, H.z + 33.33f, H.x + 33.33f));
		H += vec3(D, D, D);
		return Fract((H.x + H.y) * H.z);
	};
	const auto Noise = [&](vec2 P) {
		const vec2 I(std::floor(P.x), std::floor(P.y));
		vec2 F = P - I;
		F = F * F * (vec2(3, 3) - F * 2);
		return mix(mix(Hash(I), Hash(I + vec2(1, 0)), F.x), mix(Hash(I + vec2(0, 1)), Hash(I + vec2(1, 1)), F.x), F.y);
	};
	GLint EnvMode;
	glGetTexEnviv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, &EnvMode);
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
	glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_REPLACE);
	glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB, GL_PRIMARY_COLOR);
	glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB, GL_SRC_COLOR);
	glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, GL_MODULATE);
	glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_ALPHA, GL_TEXTURE);
	glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_ALPHA, GL_PRIMARY_COLOR);
	glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA, GL_SRC_ALPHA);
	glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_ALPHA, GL_SRC_ALPHA);
	constexpr int Steps = 6;
	const bool Quads = pCommand->m_PrimType == EPrimitiveType::QUADS;
	glBegin(GL_TRIANGLES);
	for(unsigned Primitive = 0; Primitive < pCommand->m_PrimCount; ++Primitive)
		for(int Triangle = 0; Triangle < (Quads ? 2 : 1); ++Triangle)
		{
			const int Indices[3] = {0, Triangle ? 2 : 1, Triangle ? 3 : 2};
			SPoint Original[3];
			for(int i = 0; i < 3; ++i)
			{
				const auto &V = pCommand->m_pVertices[Primitive * (Quads ? 4 : 3) + Indices[i]];
				Original[i] = {vec2(V.m_Pos.x, V.m_Pos.y), vec2(V.m_Tex.u, V.m_Tex.v), vec3(0, 0, 0), V.m_Color.a / 255.f};
			}
			SPoint Points[Steps + 1][Steps + 1];
			for(int X = 0; X <= Steps; ++X)
				for(int Y = 0; Y <= Steps - X; ++Y)
				{
					const float U = float(X) / Steps, V = float(Y) / Steps, W = 1 - U - V;
					auto &P = Points[X][Y];
					P.Pos = Original[0].Pos * W + Original[1].Pos * U + Original[2].Pos * V;
					P.UV = Original[0].UV * W + Original[1].UV * U + Original[2].UV * V;
					const float Alpha = Original[0].Alpha * W + Original[1].Alpha * U + Original[2].Alpha * V;
					float Blend;
					if(Glint.y < 0)
					{
						const vec2 UV = P.UV * 7;
						const vec2 Flow(UV.x + UV.y * .62f, UV.y - UV.x * .31f);
						const float Warp = Noise(Flow * .55f + vec2(-Glint.x * .24f, Glint.x * .15f));
						const float Veil = Noise(Flow * 1.35f + vec2(Glint.x * .29f, -Glint.x * .21f) + vec2(Warp * 1.7f, Warp * 1.7f));
						float Ribbon = .5f + .5f * std::sin((Flow.x + Warp * 1.35f) * 2.15f - Glint.x * 1.55f);
						Ribbon = Smooth(.43f, .96f, Ribbon);
						float Counter = .5f + .5f * std::sin((Flow.y - Warp) * 2.7f + Glint.x * 1.08f);
						Counter = Smooth(.68f, .99f, Counter);
						const float Pearl = Smooth(.38f, .88f, Veil * .72f + Warp * .28f);
						const float Sparkle = std::pow(std::max(0.f, 1.f - std::abs(Veil - .72f) * 9.f), 7.f) * .16f;
						const float Iridescence = .5f + .5f * std::sin(Glint.x * .92f + Flow.x * .42f + Warp * 5.7f);
						vec3 Purple = mix(vec3(.24f, .025f, .55f), vec3(.91f, .48f, 1), Iridescence);
						Purple = mix(Purple, vec3(.30f, .72f, 1), Counter * .42f);
						const vec3 UserTint(std::abs(Glint.y), Glint.z, Glint.w);
						P.Tint = mix(Purple, UserTint, .18f);
						Blend = std::clamp(.20f + Ribbon * .50f + Counter * .18f + Pearl * .18f + Sparkle, 0.f, 1.f) * .78f;
					}
					else
					{
						P.Tint = vec3(Glint.y, Glint.z, Glint.w);
						Blend = std::pow(.5f + .5f * std::sin((P.UV.x * .85f + P.UV.y * .55f) * 14 - Glint.x * 1.3f), 9.f) * .6f;
					}
					P.Tint = P.Tint * .85f + vec3(.15f, .15f, .15f);
					P.Alpha = Alpha * Blend;
				}
			const auto Emit = [](const SPoint &P) {
				glColor4f(P.Tint.x, P.Tint.y, P.Tint.z, P.Alpha);
				glTexCoord2f(P.UV.x, P.UV.y);
				glVertex2f(P.Pos.x, P.Pos.y);
			};
			for(int X = 0; X < Steps; ++X)
				for(int Y = 0; Y < Steps - X; ++Y)
				{
					Emit(Points[X][Y]);
					Emit(Points[X + 1][Y]);
					Emit(Points[X][Y + 1]);
					if(X + Y + 1 < Steps)
					{
						Emit(Points[X + 1][Y]);
						Emit(Points[X + 1][Y + 1]);
						Emit(Points[X][Y + 1]);
					}
				}
		}
	glEnd();
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, EnvMode);
}
#endif

void CCommandProcessorFragment_OpenGL::Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand)
{
#ifndef BACKEND_GL_MODERN_API
	SetState(pCommand->m_State);

	glVertexPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices);
	glTexCoordPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices + sizeof(float) * 2);
	glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices + sizeof(float) * 4);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);

#ifndef BACKEND_AS_OPENGL_ES
	// Flat silhouette passes retain texture alpha, including custom skin holes.
	// The player renderer uses offset masks for the compatibility outline/glow.
	const bool FlatMask = pCommand->m_State.m_Glint.x == -2.0f && IsTexturedState(pCommand->m_State);
	const bool FillMask = pCommand->m_State.m_Glint.x <= -5.0f && IsTexturedState(pCommand->m_State);
	GLint SavedEnvMode = GL_MODULATE;
	const auto BeginFlatMask = [&]() {
		const auto &Material = pCommand->m_State.m_Glint;
		const GLfloat aTint[4] = {Material.y, Material.z, Material.w, 1.0f};
		glGetTexEnviv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, &SavedEnvMode);
		glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, aTint);
		glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
		glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, GL_REPLACE);
		glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB, GL_CONSTANT);
		glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB, GL_SRC_COLOR);
		glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, GL_MODULATE);
		glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_ALPHA, GL_TEXTURE);
		glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_ALPHA, GL_PRIMARY_COLOR);
		glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA, GL_SRC_ALPHA);
		glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_ALPHA, GL_SRC_ALPHA);
	};
	if(FlatMask)
		BeginFlatMask();
	// Like the programmable path, glint is a material overlay. Redrawing the
	// original texture first would erase the transparent fill underneath it.
	const bool SurfaceGlint = pCommand->m_State.m_Glint.x >= 0.0f && IsTexturedState(pCommand->m_State) && pCommand->m_PrimType != EPrimitiveType::LINES;
#else
	const bool SurfaceGlint = false;
#endif

	if(!SurfaceGlint)
	{
		switch(pCommand->m_PrimType)
		{
		case EPrimitiveType::QUADS:
#ifndef BACKEND_AS_OPENGL_ES
			glDrawArrays(GL_QUADS, 0, pCommand->m_PrimCount * 4);
#endif
			break;
		case EPrimitiveType::LINES:
			glDrawArrays(GL_LINES, 0, pCommand->m_PrimCount * 2);
			break;
		case EPrimitiveType::TRIANGLES:
			glDrawArrays(GL_TRIANGLES, 0, pCommand->m_PrimCount * 3);
			break;
		default:
			dbg_assert_failed("Invalid primitive type: %d", (int)pCommand->m_PrimType);
		};
	}
#ifndef BACKEND_AS_OPENGL_ES
	if(FillMask && pCommand->m_PrimType != EPrimitiveType::LINES)
	{
		// Tint each original sprite immediately, before the next skin layer.
		// This keeps 35% fill at 35% where feet/body/outline masks overlap.
		const unsigned VertexCount = pCommand->m_PrimCount * (pCommand->m_PrimType == EPrimitiveType::QUADS ? 4 : 3);
		std::vector<CCommandBuffer::SVertex> vTinted(pCommand->m_pVertices, pCommand->m_pVertices + VertexCount);
		const float Opacity = std::clamp(-pCommand->m_State.m_Glint.x - 5.0f, 0.0f, 1.0f);
		for(auto &Vertex : vTinted)
			Vertex.m_Color.a = (unsigned char)std::round(Vertex.m_Color.a * Opacity);
		BeginFlatMask();
		glVertexPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), vTinted.data());
		glTexCoordPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (const char *)vTinted.data() + sizeof(float) * 2);
		glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(CCommandBuffer::SVertex), (const char *)vTinted.data() + sizeof(float) * 4);
		glDrawArrays(pCommand->m_PrimType == EPrimitiveType::QUADS ? GL_QUADS : GL_TRIANGLES, 0, VertexCount);
	}
	if(FlatMask || FillMask)
		glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, SavedEnvMode);
	LegacySurfaceGlint(pCommand);
#endif
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_ReadPixel(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pCommand)
{
	// get size of viewport
	GLint aViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_VIEWPORT, aViewport);
	const int h = aViewport[3];

	// fetch the pixel
	uint8_t aPixelData[3];
	GLint Alignment;
	glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(pCommand->m_Position.x, h - 1 - pCommand->m_Position.y, 1, 1, GL_RGB, GL_UNSIGNED_BYTE, aPixelData);
	glPixelStorei(GL_PACK_ALIGNMENT, Alignment);

	// fill in the information
	*pCommand->m_pColor = ColorRGBA(aPixelData[0] / 255.0f, aPixelData[1] / 255.0f, aPixelData[2] / 255.0f, 1.0f);
}

void CCommandProcessorFragment_OpenGL::Cmd_Screenshot(const CCommandBuffer::SCommand_TrySwapAndScreenshot *pCommand)
{
	// fetch image data
	GLint aViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_VIEWPORT, aViewport);

	int w = aViewport[2];
	int h = aViewport[3];

	// we allocate one more row to use when we are flipping the texture
	unsigned char *pPixelData = (unsigned char *)malloc((size_t)w * (h + 1) * 4);
	unsigned char *pTempRow = pPixelData + w * h * 4;

	// fetch the pixels
	GLint Alignment;
	glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pPixelData);
	glPixelStorei(GL_PACK_ALIGNMENT, Alignment);

	// flip the pixel because opengl works from bottom left corner
	for(int y = 0; y < h / 2; y++)
	{
		mem_copy(pTempRow, pPixelData + y * w * 4, w * 4);
		mem_copy(pPixelData + y * w * 4, pPixelData + (h - y - 1) * w * 4, w * 4);
		mem_copy(pPixelData + (h - y - 1) * w * 4, pTempRow, w * 4);
		for(int x = 0; x < w; x++)
		{
			pPixelData[y * w * 4 + x * 4 + 3] = 255;
			pPixelData[(h - y - 1) * w * 4 + x * 4 + 3] = 255;
		}
	}

	// fill in the information
	pCommand->m_pImage->m_Width = w;
	pCommand->m_pImage->m_Height = h;
	pCommand->m_pImage->m_Format = CImageInfo::FORMAT_RGBA;
	pCommand->m_pImage->m_pData = pPixelData;
}

// ------------ Mio backdrop effects, fixed function fallback (OpenGL 1.x - 3.0)
// The OpenGL 3.3 backend overrides all of this with the shader version. Without shaders the blur is
// built from a bilinear downsample pyramid made with glCopyTexSubImage2D, the glass is a rounded polygon
// textured with the blurred screen plus tint, highlight and border. Refraction, chromatic aberration and
// droplets need shaders and are skipped here.
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
static int LegacyBackdropTextureSize(int Size, bool NPOT)
{
	if(NPOT)
		return Size;
	int PowerOfTwo = 1;
	while(PowerOfTwo < Size)
		PowerOfTwo <<= 1;
	return PowerOfTwo;
}

static void LegacyBackdropDrawPolygon(const float *pVertices, const float *pTexCoords, int Count, TWGLenum Mode)
{
	glVertexPointer(2, GL_FLOAT, 0, pVertices);
	if(pTexCoords != nullptr)
	{
		glEnableClientState(GL_TEXTURE_COORD_ARRAY);
		glTexCoordPointer(2, GL_FLOAT, 0, pTexCoords);
	}
	else
	{
		glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	}
	glDrawArrays(Mode, 0, Count);
}
#endif

void CCommandProcessorFragment_OpenGL::LegacyBackdropInit()
{
	m_LegacyBackdropReady = false;
	m_LegacyBackdropValid = false;
	m_LegacyBackdropResultLevel = 0;
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	m_LegacyHasBlendEquation = glBlendEquation != nullptr;
	m_LegacyBackdropReady = true;
	g_GfxBackdropSupported = true;
	log_info("gfx/opengl", "Mio backdrop effects: using the fixed function fallback (no liquid glass refraction)%s.", m_LegacyHasBlendEquation ? "" : ", bloom unavailable");
#endif
}

void CCommandProcessorFragment_OpenGL::LegacyBackdropDestroy()
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	for(auto &Level : m_aLegacyBackdropLevels)
	{
		if(Level.m_Tex != 0)
			glDeleteTextures(1, &Level.m_Tex);
		Level = SLegacyBackdropLevel();
	}
	if(m_LegacyBackdropReady)
		g_GfxBackdropSupported = false;
#endif
	m_LegacyBackdropWidth = 0;
	m_LegacyBackdropHeight = 0;
	m_LegacyBackdropReady = false;
	m_LegacyBackdropValid = false;
}

bool CCommandProcessorFragment_OpenGL::LegacyBackdropEnsureTargets(int Width, int Height)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	if(Width <= 0 || Height <= 0)
		return false;
	if(Width == m_LegacyBackdropWidth && Height == m_LegacyBackdropHeight && m_aLegacyBackdropLevels[0].m_Tex != 0)
		return true;

	TWGLint MaxTexSize = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &MaxTexSize);

	for(auto &Level : m_aLegacyBackdropLevels)
	{
		if(Level.m_Tex != 0)
			glDeleteTextures(1, &Level.m_Tex);
		Level = SLegacyBackdropLevel();
	}
	m_LegacyBackdropWidth = 0;
	m_LegacyBackdropHeight = 0;

	for(int i = 0; i < LEGACY_BACKDROP_LEVELS; ++i)
	{
		SLegacyBackdropLevel &Level = m_aLegacyBackdropLevels[i];
		const int Shift = i == LEGACY_BACKDROP_EXTRA_LEVEL ? 1 : i;
		Level.m_Width = maximum(1, Width >> Shift);
		Level.m_Height = maximum(1, Height >> Shift);
		Level.m_TexWidth = LegacyBackdropTextureSize(Level.m_Width, m_HasNPOTTextures);
		Level.m_TexHeight = LegacyBackdropTextureSize(Level.m_Height, m_HasNPOTTextures);
		if(Level.m_TexWidth > MaxTexSize || Level.m_TexHeight > MaxTexSize)
		{
			log_warn("gfx/opengl", "Mio backdrop effects: the screen is bigger than the maximum texture size.");
			return false;
		}

		glGenTextures(1, &Level.m_Tex);
		glBindTexture(GL_TEXTURE_2D, Level.m_Tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, Level.m_TexWidth, Level.m_TexHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	}
	glBindTexture(GL_TEXTURE_2D, 0);

	m_LegacyBackdropWidth = Width;
	m_LegacyBackdropHeight = Height;
	return true;
#else
	return false;
#endif
}

void CCommandProcessorFragment_OpenGL::LegacyBackdropBegin(TWGLint *pViewport)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	// GL 2/3 compatibility renderers may leave the map shader and another
	// texture unit active. The fixed-function pass must not inherit either.
	if(m_HasShaders)
	{
		glGetIntegerv(GL_CURRENT_PROGRAM, &m_LegacyBackdropSavedProgram);
		glUseProgram(0);
	}
	if(GLEW_VERSION_1_3 || GLEW_ARB_multitexture)
	{
		glGetIntegerv(GL_ACTIVE_TEXTURE, &m_LegacyBackdropSavedActiveTexture);
		glGetIntegerv(GL_CLIENT_ACTIVE_TEXTURE, &m_LegacyBackdropSavedClientTexture);
		glActiveTexture(GL_TEXTURE0);
		glClientActiveTexture(GL_TEXTURE0);
	}
	m_LegacyBackdropSavedAlphaTest = glIsEnabled(GL_ALPHA_TEST);
	glDisable(GL_ALPHA_TEST); // bright-pass uses zero alpha; alpha testing discarded it
	glGetIntegerv(GL_VIEWPORT, pViewport);
	if(m_LastClipEnable)
	{
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}
	glDisable(GL_BLEND);
	if(m_Has3DTextures)
		glDisable(GL_TEXTURE_3D);
	if(m_Has2DArrayTextures)
		glDisable(m_2DArrayTarget);
	glEnable(GL_TEXTURE_2D);

	// draw in normalized device coordinates, SetState() sets the projection again for the next draw
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();

	glEnableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
#endif
}

void CCommandProcessorFragment_OpenGL::LegacyBackdropEnd(const TWGLint *pViewport)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();
	glViewport(pViewport[0], pViewport[1], pViewport[2], pViewport[3]);
	glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glLineWidth(1.0f);
	if(m_LegacyHasBlendEquation)
		glBlendEquation(GL_FUNC_ADD);

	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);

	glBindTexture(GL_TEXTURE_2D, 0);
	glDisable(GL_TEXTURE_2D);
	if(m_LastClipEnable)
	{
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}

	// restore the cached blend state
	switch(m_LastBlendMode)
	{
	case EBlendMode::NONE:
		glDisable(GL_BLEND);
		break;
	case EBlendMode::ADDITIVE:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		break;
	default:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		break;
	}
	if(m_LegacyBackdropSavedAlphaTest)
		glEnable(GL_ALPHA_TEST);
	else
		glDisable(GL_ALPHA_TEST);
	if(m_HasShaders)
		glUseProgram(m_LegacyBackdropSavedProgram);
	if(GLEW_VERSION_1_3 || GLEW_ARB_multitexture)
	{
		glActiveTexture(m_LegacyBackdropSavedActiveTexture);
		glClientActiveTexture(m_LegacyBackdropSavedClientTexture);
	}

#endif
}

// draws a level so that it fills a viewport of TargetWidth x TargetHeight, offsets are in source texels
void CCommandProcessorFragment_OpenGL::LegacyBackdropDrawLevel(int Level, int TargetWidth, int TargetHeight, float OffsetX, float OffsetY)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	const SLegacyBackdropLevel &Src = m_aLegacyBackdropLevels[Level];
	glViewport(0, 0, TargetWidth, TargetHeight);
	glEnable(GL_TEXTURE_2D);
	glBindTexture(GL_TEXTURE_2D, Src.m_Tex);
	const float U0 = OffsetX / (float)Src.m_TexWidth;
	const float V0 = OffsetY / (float)Src.m_TexHeight;
	const float U1 = U0 + (float)Src.m_Width / (float)Src.m_TexWidth;
	const float V1 = V0 + (float)Src.m_Height / (float)Src.m_TexHeight;
	const float aVertices[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
	const float aTexCoords[8] = {U0, V0, U1, V0, U0, V1, U1, V1};
	LegacyBackdropDrawPolygon(aVertices, aTexCoords, 4, GL_TRIANGLE_STRIP);
#endif
}

// copies the bottom-left corner of the back buffer into a level
void CCommandProcessorFragment_OpenGL::LegacyBackdropCopyTo(int Level)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	const SLegacyBackdropLevel &Dst = m_aLegacyBackdropLevels[Level];
	glBindTexture(GL_TEXTURE_2D, Dst.m_Tex);
	glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, Dst.m_Width, Dst.m_Height);
#endif
}

// copies the back buffer, builds the blurred pyramid (optionally with a bright pass) and restores the
// part of the back buffer that was used as scratch space. Must be called between Begin and End.
bool CCommandProcessorFragment_OpenGL::LegacyBackdropCaptureChain(int Depth, float Spread, float Threshold)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	int Width = (int)m_CanvasWidth;
	int Height = (int)m_CanvasHeight;
	if(Width <= 0 || Height <= 0)
	{
		TWGLint aViewport[4];
		glGetIntegerv(GL_VIEWPORT, aViewport);
		Width = aViewport[0] + aViewport[2];
		Height = aViewport[1] + aViewport[3];
	}
	if(!LegacyBackdropEnsureTargets(Width, Height))
		return false;

	LegacyBackdropCopyTo(0);
	m_LegacyBackdropResultLevel = 0;
	Depth = std::clamp(Depth, 0, LEGACY_BACKDROP_EXTRA_LEVEL - 1);
	if(Depth <= 0)
		return true;

	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	for(int Level = 1; Level <= Depth; ++Level)
	{
		const SLegacyBackdropLevel &Dst = m_aLegacyBackdropLevels[Level];
		glDisable(GL_BLEND);
		glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
		// a half sized bilinear draw averages 2x2 texels
		LegacyBackdropDrawLevel(Level - 1, Dst.m_Width, Dst.m_Height, 0.0f, 0.0f);
		if(Level == 1 && Threshold > 0.0f && m_LegacyHasBlendEquation)
		{
			// bright pass: subtract the threshold, the result is clamped at zero
			glDisable(GL_TEXTURE_2D);
			glEnable(GL_BLEND);
			glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
			glBlendFunc(GL_ONE, GL_ONE);
			glColor4f(Threshold, Threshold, Threshold, 0.0f);
			const float aVertices[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
			LegacyBackdropDrawPolygon(aVertices, nullptr, 4, GL_TRIANGLE_STRIP);
			glBlendEquation(GL_FUNC_ADD);
			glDisable(GL_BLEND);
			glEnable(GL_TEXTURE_2D);
		}
		LegacyBackdropCopyTo(Level);
	}

	// extra 4 tap blur of the deepest level to hide the bilinear blocks
	const SLegacyBackdropLevel &Deepest = m_aLegacyBackdropLevels[Depth];
	const float Offset = std::clamp(Spread, 0.5f, 3.0f);
	const float aaOffsets[4][2] = {{-Offset, -Offset}, {Offset, -Offset}, {-Offset, Offset}, {Offset, Offset}};
	glColor4f(0.25f, 0.25f, 0.25f, 0.25f);
	for(int Tap = 0; Tap < 4; ++Tap)
	{
		if(Tap == 0)
		{
			glDisable(GL_BLEND);
		}
		else
		{
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
		}
		LegacyBackdropDrawLevel(Depth, Deepest.m_Width, Deepest.m_Height, aaOffsets[Tap][0], aaOffsets[Tap][1]);
	}
	glDisable(GL_BLEND);
	glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
	// The extra texture is allocated for the largest possible level. Copy the
	// extent actually rendered, not a fixed 1/16 corner of a 1/4-sized image.
	auto &Extra = m_aLegacyBackdropLevels[LEGACY_BACKDROP_EXTRA_LEVEL];
	Extra.m_Width = Deepest.m_Width;
	Extra.m_Height = Deepest.m_Height;
	LegacyBackdropCopyTo(LEGACY_BACKDROP_EXTRA_LEVEL);
	m_LegacyBackdropResultLevel = LEGACY_BACKDROP_EXTRA_LEVEL;

	// restore the scratch area (the biggest one is level 1) from the full resolution copy
	const SLegacyBackdropLevel &Full = m_aLegacyBackdropLevels[0];
	const SLegacyBackdropLevel &Scratch = m_aLegacyBackdropLevels[1];
	glViewport(0, 0, Full.m_Width, Full.m_Height);
	glBindTexture(GL_TEXTURE_2D, Full.m_Tex);
	const float X1 = (float)Scratch.m_Width / (float)Full.m_Width * 2.0f - 1.0f;
	const float Y1 = (float)Scratch.m_Height / (float)Full.m_Height * 2.0f - 1.0f;
	const float U1 = (float)Scratch.m_Width / (float)Full.m_TexWidth;
	const float V1 = (float)Scratch.m_Height / (float)Full.m_TexHeight;
	const float aVertices[8] = {-1.0f, -1.0f, X1, -1.0f, -1.0f, Y1, X1, Y1};
	const float aTexCoords[8] = {0.0f, 0.0f, U1, 0.0f, 0.0f, V1, U1, V1};
	LegacyBackdropDrawPolygon(aVertices, aTexCoords, 4, GL_TRIANGLE_STRIP);
	return true;
#else
	return false;
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_BackdropCapture(const CCommandBuffer::SCommand_BackdropCapture *pCommand)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	if(!m_LegacyBackdropReady)
		return;

	TWGLint aViewport[4];
	LegacyBackdropBegin(aViewport);
	// the pyramid halves the size per level, so fewer levels give a similar blur strength
	const int Depth = pCommand->m_BlurPasses <= 0 ? 0 : std::clamp((pCommand->m_BlurPasses + 2) / 2 + 1, 2, LEGACY_BACKDROP_EXTRA_LEVEL - 1);
	m_LegacyBackdropValid = LegacyBackdropCaptureChain(Depth, pCommand->m_BlurSpread, 0.0f);
	LegacyBackdropEnd(aViewport);
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_BackdropDraw(const CCommandBuffer::SCommand_BackdropDraw *pCommand)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	if(!m_LegacyBackdropReady || !m_LegacyBackdropValid)
		return;

	const CCommandBuffer::SState &State = pCommand->m_State;
	const IGraphics::SBackdropRect &Rect = pCommand->m_Rect;
	const float ScreenW = State.m_ScreenBR.x - State.m_ScreenTL.x;
	const float ScreenH = State.m_ScreenBR.y - State.m_ScreenTL.y;
	if(ScreenW == 0.0f || ScreenH == 0.0f)
		return;

	TWGLint aViewport[4];
	LegacyBackdropBegin(aViewport);

	const float ScaleX = (float)aViewport[2] / ScreenW;
	const float ScaleY = (float)aViewport[3] / ScreenH;
	// window pixels, bottom-left origin
	const float X0 = aViewport[0] + (Rect.m_X - State.m_ScreenTL.x) * ScaleX;
	const float X1 = aViewport[0] + (Rect.m_X + Rect.m_W - State.m_ScreenTL.x) * ScaleX;
	const float YTop = aViewport[1] + aViewport[3] - (Rect.m_Y - State.m_ScreenTL.y) * ScaleY;
	const float YBottom = aViewport[1] + aViewport[3] - (Rect.m_Y + Rect.m_H - State.m_ScreenTL.y) * ScaleY;
	const float MinX = minimum(X0, X1);
	const float MaxX = maximum(X0, X1);
	const float MinY = minimum(YTop, YBottom);
	const float MaxY = maximum(YTop, YBottom);
	if(MaxX - MinX < 1.0f || MaxY - MinY < 1.0f)
	{
		LegacyBackdropEnd(aViewport);
		return;
	}

	const float FbW = (float)m_LegacyBackdropWidth;
	const float FbH = (float)m_LegacyBackdropHeight;
	const float PixelScale = maximum((float)aViewport[3] / 720.0f, 0.5f);
	if(Rect.m_Effect == 1)
	{
		const auto &Src = m_aLegacyBackdropLevels[0];
		const vec2 Center((MinX + MaxX) * .5f, (MinY + MaxY) * .5f);
		const vec2 Half((MaxX - MinX) * .5f, (MaxY - MinY) * .5f);
		std::vector<float> Vertices, Tex[3];
		constexpr int Rings = 10, Segments = 48;
		Vertices.reserve(Rings * Segments * 12);
		for(auto &Coords : Tex)
			Coords.reserve(Rings * Segments * 12);
		const auto Add = [&](float R, float A) {
			const vec2 Q = direction(A) * R;
			const vec2 Pixel = Center + Q * Half;
			Vertices.push_back(Pixel.x / FbW * 2 - 1);
			Vertices.push_back(Pixel.y / FbH * 2 - 1);
			const float Twist = (1 - R) * .75f + std::sin(R * 9 - Rect.m_Time * 2.8f) * .20f;
			const float Phase = std::sin(R * 8 - Rect.m_Time * 2.5f);
			const vec2 Bent = direction(A + Twist) * (R * (1 + .18f * Phase));
			const float EdgeFade = 1 - std::clamp((R - .88f) / .12f, 0.f, 1.f);
			const vec2 Offset = (Bent - Q) * Half * Rect.m_Refraction * EdgeFade;
			for(int Channel = 0; Channel < 3; ++Channel)
			{
				const vec2 Split = direction(A) * ((1 - Channel) * Rect.m_Chromatic * PixelScale * (1.5f + std::pow(R, 4.f) * 4));
				const vec2 Sample = Pixel + Offset + Split;
				Tex[Channel].push_back(std::clamp(Sample.x / FbW, 0.f, 1.f) * Src.m_Width / Src.m_TexWidth);
				Tex[Channel].push_back(std::clamp(Sample.y / FbH, 0.f, 1.f) * Src.m_Height / Src.m_TexHeight);
			}
		};
		for(int Ring = 0; Ring < Rings; ++Ring)
			for(int Segment = 0; Segment < Segments; ++Segment)
			{
				const float R0 = float(Ring) / Rings, R1 = float(Ring + 1) / Rings;
				const float A0 = Segment * 2 * pi / Segments, A1 = (Segment + 1) * 2 * pi / Segments;
				Add(R0, A0);
				Add(R1, A0);
				Add(R1, A1);
				Add(R0, A0);
				Add(R1, A1);
				Add(R0, A1);
			}
		glViewport(0, 0, m_LegacyBackdropWidth, m_LegacyBackdropHeight);
		if(State.m_ClipEnable)
		{
			glScissor(State.m_ClipX, State.m_ClipY, State.m_ClipW, State.m_ClipH);
			glEnable(GL_SCISSOR_TEST);
			m_LastClipEnable = true;
		}
		glEnable(GL_TEXTURE_2D);
		glBindTexture(GL_TEXTURE_2D, Src.m_Tex);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glColor4f(1, 1, 1, std::clamp(Rect.m_Opacity, 0.f, 1.f));
		for(int Channel = 0; Channel < 3; ++Channel)
		{
			glColorMask(Channel == 0, Channel == 1, Channel == 2, GL_FALSE);
			LegacyBackdropDrawPolygon(Vertices.data(), Tex[Channel].data(), int(Vertices.size() / 2), GL_TRIANGLES);
		}
		LegacyBackdropEnd(aViewport);
		return;
	}
	const float Radius = std::clamp(Rect.m_Rounding * minimum(std::fabs(ScaleX), std::fabs(ScaleY)), 0.0f, minimum(MaxX - MinX, MaxY - MinY) * 0.5f);

	// rounded rectangle outline, counter clockwise starting at the top right corner
	constexpr int SEGMENTS = 6;
	constexpr int OUTLINE_COUNT = 4 * (SEGMENTS + 1);
	float aOutline[OUTLINE_COUNT * 2];
	const struct
	{
		int m_Corner;
		float m_X;
		float m_Y;
		float m_SignX;
		float m_SignY;
		float m_StartAngle;
	} aCorners[4] = {
		{IGraphics::CORNER_TR, MaxX, MaxY, -1.0f, -1.0f, 0.0f},
		{IGraphics::CORNER_TL, MinX, MaxY, 1.0f, -1.0f, pi * 0.5f},
		{IGraphics::CORNER_BL, MinX, MinY, 1.0f, 1.0f, pi},
		{IGraphics::CORNER_BR, MaxX, MinY, -1.0f, 1.0f, pi * 1.5f},
	};
	int Point = 0;
	for(const auto &Corner : aCorners)
	{
		const float R = (Rect.m_Corners & Corner.m_Corner) ? Radius : 0.0f;
		const float CenterX = Corner.m_X + Corner.m_SignX * R;
		const float CenterY = Corner.m_Y + Corner.m_SignY * R;
		for(int i = 0; i <= SEGMENTS; ++i)
		{
			const float Angle = Corner.m_StartAngle + (pi * 0.5f) * (float)i / (float)SEGMENTS;
			aOutline[Point * 2] = CenterX + std::cos(Angle) * R;
			aOutline[Point * 2 + 1] = CenterY + std::sin(Angle) * R;
			++Point;
		}
	}

	// triangle fan: center + outline + first outline point again
	constexpr int FAN_COUNT = OUTLINE_COUNT + 2;
	float aFanPx[FAN_COUNT * 2];
	aFanPx[0] = (MinX + MaxX) * 0.5f;
	aFanPx[1] = (MinY + MaxY) * 0.5f;
	for(int i = 0; i < OUTLINE_COUNT; ++i)
	{
		aFanPx[(i + 1) * 2] = aOutline[i * 2];
		aFanPx[(i + 1) * 2 + 1] = aOutline[i * 2 + 1];
	}
	aFanPx[(FAN_COUNT - 1) * 2] = aOutline[0];
	aFanPx[(FAN_COUNT - 1) * 2 + 1] = aOutline[1];

	const int Level = (Rect.m_BlurMix >= 0.5f) ? m_LegacyBackdropResultLevel : 0;
	const SLegacyBackdropLevel &Src = m_aLegacyBackdropLevels[Level];
	float aFanNdc[FAN_COUNT * 2];
	float aFanTex[FAN_COUNT * 2];
	const vec2 LensCenter((MinX + MaxX) * 0.5f, (MinY + MaxY) * 0.5f);
	for(int i = 0; i < FAN_COUNT; ++i)
	{
		const float U = aFanPx[i * 2] / FbW;
		const float V = aFanPx[i * 2 + 1] / FbH;
		aFanNdc[i * 2] = U * 2.0f - 1.0f;
		aFanNdc[i * 2 + 1] = V * 2.0f - 1.0f;
		// Match the shader's body magnification around the panel center. Sampling
		// at the vertex position only distorted panels crossing the screen edge,
		// where clamping the UVs happened to stretch the captured backdrop.
		const vec2 Pixel(aFanPx[i * 2], aFanPx[i * 2 + 1]);
		const vec2 Sample = Pixel - (Pixel - LensCenter) * (Rect.m_Refraction * 0.06f);
		aFanTex[i * 2] = std::clamp(Sample.x / FbW, 0.0f, 1.0f) * (float)Src.m_Width / (float)Src.m_TexWidth;
		aFanTex[i * 2 + 1] = std::clamp(Sample.y / FbH, 0.0f, 1.0f) * (float)Src.m_Height / (float)Src.m_TexHeight;
	}
	float aOutlineNdc[OUTLINE_COUNT * 2];
	for(int i = 0; i < OUTLINE_COUNT; ++i)
	{
		aOutlineNdc[i * 2] = aOutline[i * 2] / FbW * 2.0f - 1.0f;
		aOutlineNdc[i * 2 + 1] = aOutline[i * 2 + 1] / FbH * 2.0f - 1.0f;
	}

	glViewport(0, 0, m_LegacyBackdropWidth, m_LegacyBackdropHeight);
	if(State.m_ClipEnable)
	{
		glScissor(State.m_ClipX, State.m_ClipY, State.m_ClipW, State.m_ClipH);
		glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	const float Opacity = std::clamp(Rect.m_Opacity, 0.0f, 1.0f);
	const float Brightness = std::clamp(Rect.m_Brightness, 0.0f, 1.0f);

	// blurred backdrop
	glEnable(GL_TEXTURE_2D);
	glBindTexture(GL_TEXTURE_2D, Src.m_Tex);
	glColor4f(Brightness, Brightness, Brightness, Opacity);
	LegacyBackdropDrawPolygon(aFanNdc, aFanTex, FAN_COUNT, GL_TRIANGLE_FAN);
	if(Rect.m_Brightness > 1.0f)
	{
		// brighten with an additive pass, colors are clamped to 1 in fixed function
		const float Extra = std::clamp(Rect.m_Brightness - 1.0f, 0.0f, 1.0f) * Opacity;
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		glColor4f(1.0f, 1.0f, 1.0f, Extra);
		LegacyBackdropDrawPolygon(aFanNdc, aFanTex, FAN_COUNT, GL_TRIANGLE_FAN);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	// tint
	glDisable(GL_TEXTURE_2D);
	if(Rect.m_Tint.a > 0.0f)
	{
		glColor4f(Rect.m_Tint.r, Rect.m_Tint.g, Rect.m_Tint.b, std::clamp(Rect.m_Tint.a, 0.0f, 1.0f) * Opacity);
		LegacyBackdropDrawPolygon(aFanNdc, nullptr, FAN_COUNT, GL_TRIANGLE_FAN);
	}

	// soft highlight on the upper half, a cheap stand-in for the rim light
	if(Rect.m_RimLight > 0.0f && MaxY - MinY > 6.0f)
	{
		const float CutY = MinY + (MaxY - MinY) * 0.55f;
		float aHighlight[FAN_COUNT * 2];
		for(int i = 0; i < FAN_COUNT; ++i)
		{
			aHighlight[i * 2] = aFanNdc[i * 2];
			aHighlight[i * 2 + 1] = maximum(aFanPx[i * 2 + 1], CutY) / FbH * 2.0f - 1.0f;
		}
		glColor4f(1.0f, 1.0f, 1.0f, 0.06f * std::clamp(Rect.m_RimLight, 0.0f, 1.0f) * Opacity);
		LegacyBackdropDrawPolygon(aHighlight, nullptr, FAN_COUNT, GL_TRIANGLE_FAN);
	}

	// Water droplets also work without programmable shaders. A bounded collection
	// of small lens meshes refracts the sharp framebuffer copy, never a UI atlas.
	if(Rect.m_Droplets > 0.f)
	{
		struct SDropVertex
		{
			vec2 Pos, UV;
			vec4 Color;
		};
		const auto &Sharp = m_aLegacyBackdropLevels[0];
		const auto Fract = [](float V) { return V - std::floor(V); };
		const auto Hash = [&](vec2 P) {
			vec3 H(Fract(P.x * .1031f), Fract(P.y * .1031f), Fract(P.x * .1031f));
			const float D = dot(H, vec3(H.y + 33.33f, H.z + 33.33f, H.x + 33.33f));
			H += vec3(D, D, D);
			return Fract((H.x + H.y) * H.z);
		};
		const auto Smooth = [](float A, float B, float V) {
			const float F = std::clamp((V - A) / (B - A), 0.f, 1.f);
			return F * F * (3 - 2 * F);
		};
		const float Strength = std::clamp(Rect.m_Droplets, 0.f, 1.f) * Opacity;
		const vec2 Half((MaxX - MinX) * .5f, (MaxY - MinY) * .5f);
		const vec2 Center((MaxX + MinX) * .5f, (MaxY + MinY) * .5f);
		const auto PanelMask = [&](vec2 Pixel) {
			const vec2 P = Pixel - Center;
			const int Corner = P.x > 0 ? (P.y > 0 ? IGraphics::CORNER_TR : IGraphics::CORNER_BR) : (P.y > 0 ? IGraphics::CORNER_TL : IGraphics::CORNER_BL);
			const float R = (Rect.m_Corners & Corner) ? Radius : 0;
			const vec2 Q(std::fabs(P.x) - Half.x + R, std::fabs(P.y) - Half.y + R);
			const float Dist = std::min(std::max(Q.x, Q.y), 0.f) + length(vec2(std::max(Q.x, 0.f), std::max(Q.y, 0.f))) - R;
			return std::clamp(.5f - Dist, 0.f, 1.f);
		};
		constexpr int Rings = 3, Segments = 12;
		SDropVertex Vertices[Rings * Segments * 6];
		const auto DrawDrop = [&](vec2 DropCenter, float DropRadius, float Fade) {
			if(Fade < .01f || DropCenter.x + DropRadius < MinX || DropCenter.y + DropRadius < MinY || DropCenter.x - DropRadius > MaxX || DropCenter.y - DropRadius > MaxY)
				return;
			int Count = 0;
			const auto Add = [&](float R, float A) {
				const vec2 N = direction(A) * R;
				const vec2 Pixel = DropCenter + N * DropRadius;
				const vec2 Sample = Pixel + N * (DropRadius * (1 - R) * 2.2f);
				const float Alpha = (1 - Smooth(.65f, 1.f, R)) * Fade * Strength * PanelMask(Pixel);
				const float Facing = dot(N, vec2(-.45f, .9f));
				const float Light = .92f + std::max(Facing, 0.f) * .08f - Smooth(.55f, 1.f, R) * std::max(-Facing, 0.f) * .3f;
				Vertices[Count++] = {vec2(Pixel.x / FbW * 2 - 1, Pixel.y / FbH * 2 - 1), vec2(std::clamp(Sample.x / FbW, 0.f, 1.f) * Sharp.m_Width / Sharp.m_TexWidth, std::clamp(Sample.y / FbH, 0.f, 1.f) * Sharp.m_Height / Sharp.m_TexHeight), vec4(Light, Light, Light, Alpha)};
			};
			for(int Ring = 0; Ring < Rings; ++Ring)
				for(int Segment = 0; Segment < Segments; ++Segment)
				{
					const float R0 = float(Ring) / Rings, R1 = float(Ring + 1) / Rings;
					const float A0 = Segment * 2 * pi / Segments, A1 = (Segment + 1) * 2 * pi / Segments;
					Add(R0, A0);
					Add(R1, A0);
					Add(R1, A1);
					Add(R0, A0);
					Add(R1, A1);
					Add(R0, A1);
				}
			glEnable(GL_TEXTURE_2D);
			glBindTexture(GL_TEXTURE_2D, Sharp.m_Tex);
			glEnableClientState(GL_TEXTURE_COORD_ARRAY);
			glEnableClientState(GL_COLOR_ARRAY);
			glVertexPointer(2, GL_FLOAT, sizeof(SDropVertex), &Vertices[0].Pos);
			glTexCoordPointer(2, GL_FLOAT, sizeof(SDropVertex), &Vertices[0].UV);
			glColorPointer(4, GL_FLOAT, sizeof(SDropVertex), &Vertices[0].Color);
			glDrawArrays(GL_TRIANGLES, 0, Count);
			// A small curved highlight keeps the bead visible on a flat sky too.
			for(int i = 0; i < Count; ++i)
			{
				auto &V = Vertices[i];
				const vec2 Pixel((V.Pos.x + 1) * FbW * .5f, (V.Pos.y + 1) * FbH * .5f);
				const vec2 N = (Pixel - DropCenter) / DropRadius;
				const float Highlight = std::pow(std::max(0.f, dot(N, vec2(-.45f, .9f))), 4.f);
				V.Color = vec4(.78f, .88f, 1.f, V.Color.w * Highlight * .65f);
			}
			glDisable(GL_TEXTURE_2D);
			glDrawArrays(GL_TRIANGLES, 0, Count);
			glDisableClientState(GL_COLOR_ARRAY);
		};
		const float Cell = std::clamp(std::min(MaxX - MinX, MaxY - MinY) * .75f, 12.f * PixelScale, 30.f * PixelScale);
		// Bound work even if a future caller applies rain to a full-screen pane.
		int DropBudget = 192;
		for(int Layer = 0; Layer < 2 && DropBudget > 0; ++Layer)
		{
			const float Step = Cell * (Layer ? 1.7f : 1.f);
			const vec2 Offset = Layer ? vec2(31.7f, 11.3f) * PixelScale : vec2(0, 0);
			for(int X = -1; X <= int((MaxX - MinX + Offset.x) / Step) + 1 && DropBudget > 0; ++X)
				for(int Y = -1; Y <= int((MaxY - MinY + Offset.y) / Step) + 1 && DropBudget > 0; ++Y)
				{
					const vec2 Id(X, Y);
					if(Hash(Id + vec2(17.13f, 17.13f)) < .3f)
						continue;
					const vec2 H(Hash(Id), Hash(Id + vec2(4.21f, 4.21f)));
					const float Life = Fract((Rect.m_Time * (Layer ? .8f : 1.f) + (Layer ? 3.f : 0.f)) * (.03f + H.x * .04f) + H.y);
					const float Fade = Smooth(0.f, .08f, Life) * (1 - Smooth(.75f, 1.f, Life));
					const vec2 DropCenter = vec2(MinX, MinY) + (Id + vec2(.5f, .5f) + (H - vec2(.5f, .5f)) * .35f) * Step - Offset;
					DrawDrop(DropCenter, Step * mix(.16f, .30f, Hash(Id + vec2(3.7f, 3.7f))) * (.6f + .4f * Fade), Fade);
					--DropBudget;
				}
		}
		for(int X = 0; X <= int((MaxX - MinX) / (Cell * 1.4f)) && DropBudget > 0; ++X)
		{
			const float ColumnHash = Hash(vec2(X, 4.21f));
			const float Phase = Rect.m_Time * (.10f + ColumnHash * .18f) + ColumnHash * 7.f;
			const float Step = Cell * 1.4f, Height = Step * 2.5f;
			for(int Y = -1; Y <= int((MaxY - MinY) / Height) + 1 && DropBudget > 0; ++Y)
			{
				const vec2 Id(X, Y + std::floor(Phase));
				if(Hash(Id + vec2(9.31f, 9.31f)) < .62f)
					continue;
				const vec2 DropCenter(MinX + (X + .5f + (Hash(Id) - .5f) * .4f) * Step, MinY + (Y + .25f - Fract(Phase)) * Height);
				DrawDrop(DropCenter, Step * .2f, 1.f);
				--DropBudget;
			}
		}
		glDisable(GL_TEXTURE_2D);
		glDisableClientState(GL_COLOR_ARRAY);
	}

	// border
	if(Rect.m_BorderWidth > 0.0f && Rect.m_BorderColor.a > 0.0f)
	{
		glLineWidth(maximum(1.0f, Rect.m_BorderWidth * PixelScale));
		glColor4f(Rect.m_BorderColor.r, Rect.m_BorderColor.g, Rect.m_BorderColor.b, std::clamp(Rect.m_BorderColor.a, 0.0f, 1.0f) * maximum(Opacity, 0.35f));
		LegacyBackdropDrawPolygon(aOutlineNdc, nullptr, OUTLINE_COUNT, GL_LINE_LOOP);
	}
	else if(Rect.m_RimLight > 0.0f)
	{
		glColor4f(1.0f, 1.0f, 1.0f, 0.12f * std::clamp(Rect.m_RimLight, 0.0f, 1.0f) * Opacity);
		LegacyBackdropDrawPolygon(aOutlineNdc, nullptr, OUTLINE_COUNT, GL_LINE_LOOP);
	}

	LegacyBackdropEnd(aViewport);
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_Bloom(const CCommandBuffer::SCommand_Bloom *pCommand)
{
#if !defined(BACKEND_GL_MODERN_API) && !defined(BACKEND_AS_OPENGL_ES)
	// without a subtracting blend equation there is no bright pass, everything would glow
	if(!m_LegacyBackdropReady || !m_LegacyHasBlendEquation || pCommand->m_Intensity <= 0.0f)
		return;

	TWGLint aViewport[4];
	LegacyBackdropBegin(aViewport);
	const int Depth = std::clamp(pCommand->m_Passes + 1, 2, LEGACY_BACKDROP_EXTRA_LEVEL - 1);
	if(LegacyBackdropCaptureChain(Depth, 1.0f, pCommand->m_Threshold))
	{
		// additive composite onto the screen
		const SLegacyBackdropLevel &Src = m_aLegacyBackdropLevels[m_LegacyBackdropResultLevel];
		glViewport(0, 0, m_LegacyBackdropWidth, m_LegacyBackdropHeight);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
		glEnable(GL_TEXTURE_2D);
		glBindTexture(GL_TEXTURE_2D, Src.m_Tex);
		const float U1 = (float)Src.m_Width / (float)Src.m_TexWidth;
		const float V1 = (float)Src.m_Height / (float)Src.m_TexHeight;
		const float aVertices[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
		const float aTexCoords[8] = {0.0f, 0.0f, U1, 0.0f, 0.0f, V1, U1, V1};
		float Remaining = minimum(pCommand->m_Intensity, 3.0f);
		while(Remaining > 0.001f)
		{
			const float Strength = minimum(Remaining, 1.0f);
			glColor4f(Strength, Strength, Strength, 1.0f);
			LegacyBackdropDrawPolygon(aVertices, aTexCoords, 4, GL_TRIANGLE_STRIP);
			Remaining -= Strength;
		}
	}
	// the chain now contains bloom data, a new capture is required for glass
	m_LegacyBackdropValid = false;
	LegacyBackdropEnd(aViewport);
#endif
}

CCommandProcessorFragment_OpenGL::CCommandProcessorFragment_OpenGL()
{
	m_vTextures.resize(CCommandBuffer::MAX_TEXTURES);
	m_HasShaders = false;
}

ERunCommandReturnTypes CCommandProcessorFragment_OpenGL::RunCommand(const CCommandBuffer::SCommand *pBaseCommand)
{
	switch(pBaseCommand->m_Cmd)
	{
	case CCommandProcessorFragment_OpenGL::CMD_INIT:
		Cmd_Init(static_cast<const SCommand_Init *>(pBaseCommand));
		break;
	case CCommandProcessorFragment_OpenGL::CMD_SHUTDOWN:
		LegacyBackdropDestroy();
		Cmd_Shutdown(static_cast<const SCommand_Shutdown *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXTURE_CREATE:
		Cmd_Texture_Create(static_cast<const CCommandBuffer::SCommand_Texture_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXTURE_DESTROY:
		Cmd_Texture_Destroy(static_cast<const CCommandBuffer::SCommand_Texture_Destroy *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURES_CREATE:
		Cmd_TextTextures_Create(static_cast<const CCommandBuffer::SCommand_TextTextures_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURES_DESTROY:
		Cmd_TextTextures_Destroy(static_cast<const CCommandBuffer::SCommand_TextTextures_Destroy *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURE_UPDATE:
		Cmd_TextTexture_Update(static_cast<const CCommandBuffer::SCommand_TextTexture_Update *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_CLEAR:
		Cmd_Clear(static_cast<const CCommandBuffer::SCommand_Clear *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER:
		Cmd_Render(static_cast<const CCommandBuffer::SCommand_Render *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TEX3D:
		Cmd_RenderTex3D(static_cast<const CCommandBuffer::SCommand_RenderTex3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TRY_SWAP_AND_READ_PIXEL:
		Cmd_ReadPixel(static_cast<const CCommandBuffer::SCommand_TrySwapAndReadPixel *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TRY_SWAP_AND_SCREENSHOT:
		Cmd_Screenshot(static_cast<const CCommandBuffer::SCommand_TrySwapAndScreenshot *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_UPDATE_VIEWPORT:
		Cmd_Update_Viewport(static_cast<const CCommandBuffer::SCommand_Update_Viewport *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_BACKDROP_CAPTURE:
		Cmd_BackdropCapture(static_cast<const CCommandBuffer::SCommand_BackdropCapture *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_BACKDROP_DRAW:
		Cmd_BackdropDraw(static_cast<const CCommandBuffer::SCommand_BackdropDraw *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_BLOOM:
		Cmd_Bloom(static_cast<const CCommandBuffer::SCommand_Bloom *>(pBaseCommand));
		break;

	case CCommandBuffer::CMD_CREATE_BUFFER_OBJECT: Cmd_CreateBufferObject(static_cast<const CCommandBuffer::SCommand_CreateBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_UPDATE_BUFFER_OBJECT: Cmd_UpdateBufferObject(static_cast<const CCommandBuffer::SCommand_UpdateBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RECREATE_BUFFER_OBJECT: Cmd_RecreateBufferObject(static_cast<const CCommandBuffer::SCommand_RecreateBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_COPY_BUFFER_OBJECT: Cmd_CopyBufferObject(static_cast<const CCommandBuffer::SCommand_CopyBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_DELETE_BUFFER_OBJECT: Cmd_DeleteBufferObject(static_cast<const CCommandBuffer::SCommand_DeleteBufferObject *>(pBaseCommand)); break;

	case CCommandBuffer::CMD_CREATE_BUFFER_CONTAINER: Cmd_CreateBufferContainer(static_cast<const CCommandBuffer::SCommand_CreateBufferContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_UPDATE_BUFFER_CONTAINER: Cmd_UpdateBufferContainer(static_cast<const CCommandBuffer::SCommand_UpdateBufferContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_DELETE_BUFFER_CONTAINER: Cmd_DeleteBufferContainer(static_cast<const CCommandBuffer::SCommand_DeleteBufferContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_INDICES_REQUIRED_NUM_NOTIFY: Cmd_IndicesRequiredNumNotify(static_cast<const CCommandBuffer::SCommand_IndicesRequiredNumNotify *>(pBaseCommand)); break;

	case CCommandBuffer::CMD_RENDER_TILE_LAYER: Cmd_RenderTileLayer(static_cast<const CCommandBuffer::SCommand_RenderTileLayer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_BORDER_TILE: Cmd_RenderBorderTile(static_cast<const CCommandBuffer::SCommand_RenderBorderTile *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_LAYER: Cmd_RenderQuadLayer(static_cast<const CCommandBuffer::SCommand_RenderQuadLayer *>(pBaseCommand), false); break;
	case CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED: Cmd_RenderQuadLayer(static_cast<const CCommandBuffer::SCommand_RenderQuadLayer *>(pBaseCommand), true); break;
	case CCommandBuffer::CMD_RENDER_TEXT: Cmd_RenderText(static_cast<const CCommandBuffer::SCommand_RenderText *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER: Cmd_RenderQuadContainer(static_cast<const CCommandBuffer::SCommand_RenderQuadContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX: Cmd_RenderQuadContainerEx(static_cast<const CCommandBuffer::SCommand_RenderQuadContainerEx *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE: Cmd_RenderQuadContainerAsSpriteMultiple(static_cast<const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *>(pBaseCommand)); break;
	default: return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_UNHANDLED;
	}

	return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_HANDLED;
}

// ------------ CCommandProcessorFragment_OpenGL2

void CCommandProcessorFragment_OpenGL2::UseProgram(CGLSLTWProgram *pProgram)
{
	pProgram->UseProgram();
}

void CCommandProcessorFragment_OpenGL2::SetState(const CCommandBuffer::SState &State, CGLSLTWProgram *pProgram, bool Use2DArrayTextures)
{
	if(m_LastBlendMode == EBlendMode::NONE)
	{
		m_LastBlendMode = EBlendMode::ALPHA;
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}
	if(State.m_BlendMode != m_LastBlendMode && State.m_BlendMode != EBlendMode::NONE)
	{
		// blend
		switch(State.m_BlendMode)
		{
		case EBlendMode::NONE:
			// We don't really need this anymore
			// glDisable(GL_BLEND);
			break;
		case EBlendMode::ALPHA:
			// glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
		case EBlendMode::ADDITIVE:
			// glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE);
			break;
		default:
			dbg_assert_failed("Invalid blend mode: %d", (int)State.m_BlendMode);
		};

		m_LastBlendMode = State.m_BlendMode;
	}

	// clip
	if(State.m_ClipEnable)
	{
		glScissor(State.m_ClipX, State.m_ClipY, State.m_ClipW, State.m_ClipH);
		glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	else if(m_LastClipEnable)
	{
		// Don't disable it always
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}

	if(!IsNewApi())
	{
		glDisable(GL_TEXTURE_2D);
		if(!m_HasShaders)
		{
			if(m_Has3DTextures)
				glDisable(GL_TEXTURE_3D);
			if(m_Has2DArrayTextures)
			{
				glDisable(m_2DArrayTarget);
			}
		}
	}

	// texture
	if(IsTexturedState(State))
	{
		int Slot = 0;
		if(!Use2DArrayTextures)
		{
			if(!IsNewApi() && !m_HasShaders)
				glEnable(GL_TEXTURE_2D);
			glBindTexture(GL_TEXTURE_2D, m_vTextures[State.m_Texture].m_Tex);
			if(IsNewApi())
				glBindSampler(Slot, m_vTextures[State.m_Texture].m_Sampler);
		}
		else
		{
			if(!m_Has2DArrayTextures)
			{
				if(!IsNewApi() && !m_HasShaders)
					glEnable(GL_TEXTURE_3D);
				glBindTexture(GL_TEXTURE_3D, m_vTextures[State.m_Texture].m_Tex2DArray);
				if(IsNewApi())
					glBindSampler(Slot, m_vTextures[State.m_Texture].m_Sampler2DArray);
			}
			else
			{
				if(!IsNewApi() && !m_HasShaders)
					glEnable(m_2DArrayTarget);
				glBindTexture(m_2DArrayTarget, m_vTextures[State.m_Texture].m_Tex2DArray);
				if(IsNewApi())
					glBindSampler(Slot, m_vTextures[State.m_Texture].m_Sampler2DArray);
			}
		}

		if(pProgram->m_LastTextureSampler != Slot)
		{
			pProgram->SetUniform(pProgram->m_LocTextureSampler, Slot);
			pProgram->m_LastTextureSampler = Slot;
		}

		if(m_vTextures[State.m_Texture].m_LastWrapMode != State.m_WrapMode && !Use2DArrayTextures)
		{
			switch(State.m_WrapMode)
			{
			case EWrapMode::REPEAT:
				if(IsNewApi())
				{
					glSamplerParameteri(m_vTextures[State.m_Texture].m_Sampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
					glSamplerParameteri(m_vTextures[State.m_Texture].m_Sampler, GL_TEXTURE_WRAP_T, GL_REPEAT);
				}
				break;
			case EWrapMode::CLAMP:
				if(IsNewApi())
				{
					glSamplerParameteri(m_vTextures[State.m_Texture].m_Sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
					glSamplerParameteri(m_vTextures[State.m_Texture].m_Sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				}
				break;
			default:
				dbg_assert_failed("Invalid wrap mode: %d", (int)State.m_WrapMode);
			};
			m_vTextures[State.m_Texture].m_LastWrapMode = State.m_WrapMode;
		}
	}

	if(pProgram->m_LastScreenTL != State.m_ScreenTL || pProgram->m_LastScreenBR != State.m_ScreenBR)
	{
		pProgram->m_LastScreenTL = State.m_ScreenTL;
		pProgram->m_LastScreenBR = State.m_ScreenBR;

		// screen mapping
		// orthographic projection matrix
		// the z coordinate is the same for every vertex, so just ignore the z coordinate and set it in the shaders
		float m[2 * 4] = {
			2.f / (State.m_ScreenBR.x - State.m_ScreenTL.x),
			0,
			0,
			-((State.m_ScreenBR.x + State.m_ScreenTL.x) / (State.m_ScreenBR.x - State.m_ScreenTL.x)),
			0,
			(2.f / (State.m_ScreenTL.y - State.m_ScreenBR.y)),
			0,
			-((State.m_ScreenTL.y + State.m_ScreenBR.y) / (State.m_ScreenTL.y - State.m_ScreenBR.y)),
		};

		// transpose bcs of column-major order of opengl
		glUniformMatrix4x2fv(pProgram->m_LocPos, 1, true, (float *)&m);
	}
}

#ifndef BACKEND_GL_MODERN_API
bool CCommandProcessorFragment_OpenGL2::DoAnalyzeStep(size_t CheckCount, size_t VerticesCount, uint8_t aFakeTexture[], size_t SingleImageSize)
{
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	int Slot = 0;
	if(m_HasShaders)
	{
		CGLSLTWProgram *pProgram = m_pPrimitive3DProgramTextured;
		UseProgram(pProgram);

		pProgram->SetUniform(pProgram->m_LocTextureSampler, Slot);

		float m[2 * 4] = {
			1, 0, 0, 0,
			0, 1, 0, 0};

		// transpose bcs of column-major order of opengl
		glUniformMatrix4x2fv(pProgram->m_LocPos, 1, true, (float *)&m);
	}
	else
	{
		glMatrixMode(GL_PROJECTION);
		glLoadIdentity();
		glOrtho(-1, 1, -1, 1, -10.0f, 10.f);
	}

	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);

	glVertexPointer(2, GL_FLOAT, sizeof(m_aStreamVertices[0]), m_aStreamVertices);
	glColorPointer(4, GL_FLOAT, sizeof(m_aStreamVertices[0]), (uint8_t *)m_aStreamVertices + (ptrdiff_t)(sizeof(vec2)));
	glTexCoordPointer(3, GL_FLOAT, sizeof(m_aStreamVertices[0]), (uint8_t *)m_aStreamVertices + (ptrdiff_t)(sizeof(vec2) + sizeof(vec4)));

	glDrawArrays(GL_QUADS, 0, VerticesCount);

	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);

	if(m_HasShaders)
	{
		glUseProgram(0);
	}

	glFinish();

	GLint aViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_VIEWPORT, aViewport);

	int w = aViewport[2];
	int h = aViewport[3];

	size_t PixelDataSize = (size_t)w * h * 3;
	if(PixelDataSize == 0)
		return false;
	uint8_t *pPixelData = (uint8_t *)malloc(PixelDataSize);

	// fetch the pixels
	GLint Alignment;
	glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, pPixelData);
	glPixelStorei(GL_PACK_ALIGNMENT, Alignment);

	// now analyse the image data
	bool CheckFailed = false;
	int WidthTile = w / 16;
	int HeightTile = h / 16;
	int StartX = WidthTile / 2;
	int StartY = HeightTile / 2;
	for(size_t d = 0; d < CheckCount; ++d)
	{
		int CurX = (int)d % 16;
		int CurY = (int)d / 16;

		int CheckX = StartX + CurX * WidthTile;
		int CheckY = StartY + CurY * HeightTile;

		ptrdiff_t OffsetPixelData = (CheckY * (w * 3)) + (CheckX * 3);
		ptrdiff_t OffsetFakeTexture = SingleImageSize * d;
		OffsetPixelData = std::clamp<ptrdiff_t>(OffsetPixelData, 0, (ptrdiff_t)PixelDataSize);
		OffsetFakeTexture = std::clamp<ptrdiff_t>(OffsetFakeTexture, 0, (ptrdiff_t)(SingleImageSize * CheckCount));
		uint8_t *pPixel = pPixelData + OffsetPixelData;
		uint8_t *pPixelTex = aFakeTexture + OffsetFakeTexture;
		for(size_t i = 0; i < 3; ++i)
		{
			if((pPixel[i] < pPixelTex[i] - 25) || (pPixel[i] > pPixelTex[i] + 25))
			{
				CheckFailed = true;
				break;
			}
		}
	}

	free(pPixelData);
	return !CheckFailed;
}

bool CCommandProcessorFragment_OpenGL2::IsTileMapAnalysisSucceeded()
{
	glClearColor(0, 0, 0, 1);

	// create fake texture 1024x1024
	const size_t ImageWidth = 1024;
	const size_t ImageHeight = 1024;
	uint8_t *pFakeTexture = (uint8_t *)malloc(sizeof(uint8_t) * ImageWidth * ImageHeight * 4);
	// fill by colors stepping by 50 => (255 / 50 ~ 5) => 5 times 3(color channels) = 5 ^ 3 = 125 possibilities to check
	size_t CheckCount = 5 * 5 * 5;
	// always fill 4 pixels of the texture, so the sampling is accurate
	int aCurColor[4] = {25, 25, 25, 255};
	const size_t SingleImageWidth = 64;
	const size_t SingleImageHeight = 64;
	size_t SingleImageSize = SingleImageWidth * SingleImageHeight * 4;
	for(size_t d = 0; d < CheckCount; ++d)
	{
		uint8_t *pCurFakeTexture = pFakeTexture + (ptrdiff_t)(SingleImageSize * d);

		uint8_t aCurColorUint8[SingleImageWidth * SingleImageHeight * 4];
		for(size_t y = 0; y < SingleImageHeight; ++y)
		{
			for(size_t x = 0; x < SingleImageWidth; ++x)
			{
				for(size_t i = 0; i < 4; ++i)
				{
					aCurColorUint8[(y * SingleImageWidth * 4) + (x * 4) + i] = (uint8_t)aCurColor[i];
				}
			}
		}
		mem_copy(pCurFakeTexture, aCurColorUint8, sizeof(aCurColorUint8));

		aCurColor[2] += 50;
		if(aCurColor[2] > 225)
		{
			aCurColor[2] -= 250;
			aCurColor[1] += 50;
		}
		if(aCurColor[1] > 225)
		{
			aCurColor[1] -= 250;
			aCurColor[0] += 50;
		}
		if(aCurColor[0] > 225)
		{
			break;
		}
	}

	// upload the texture
	GLuint FakeTexture;
	glGenTextures(1, &FakeTexture);

	GLenum Target = GL_TEXTURE_3D;
	if(m_Has2DArrayTextures)
	{
		Target = m_2DArrayTarget;
	}

	glBindTexture(Target, FakeTexture);
	glTexParameteri(Target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	if(!m_Has2DArrayTextures)
	{
		glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	}
	else
	{
		glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(Target, GL_GENERATE_MIPMAP, GL_TRUE);
	}

	glTexParameteri(Target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(Target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(Target, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

	glTexImage3D(Target, 0, GL_RGBA, ImageWidth / 16, ImageHeight / 16, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, pFakeTexture);

	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_SCISSOR_TEST);

	if(!m_HasShaders)
	{
		glDisable(GL_TEXTURE_2D);
		if(m_Has3DTextures)
			glDisable(GL_TEXTURE_3D);
		if(m_Has2DArrayTextures)
		{
			glDisable(m_2DArrayTarget);
		}

		if(!m_Has2DArrayTextures)
		{
			glEnable(GL_TEXTURE_3D);
			glBindTexture(GL_TEXTURE_3D, FakeTexture);
		}
		else
		{
			glEnable(m_2DArrayTarget);
			glBindTexture(m_2DArrayTarget, FakeTexture);
		}
	}

	static_assert(sizeof(m_aStreamVertices) / sizeof(m_aStreamVertices[0]) >= 256 * 4, "Keep the number of stream vertices >= 256 * 4.");

	size_t VertexCount = 0;
	for(size_t i = 0; i < CheckCount; ++i)
	{
		float XPos = (float)(i % 16);
		float YPos = (float)(i / 16);

		GL_SVertexTex3D *pVertex = &m_aStreamVertices[VertexCount++];
		GL_SVertexTex3D *pVertexBefore = pVertex;
		pVertex->m_Pos.x = XPos / 16.f;
		pVertex->m_Pos.y = YPos / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 0;
		pVertex->m_Tex.v = 0;

		pVertex = &m_aStreamVertices[VertexCount++];
		pVertex->m_Pos.x = XPos / 16.f + 1.f / 16.f;
		pVertex->m_Pos.y = YPos / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 1;
		pVertex->m_Tex.v = 0;

		pVertex = &m_aStreamVertices[VertexCount++];
		pVertex->m_Pos.x = XPos / 16.f + 1.f / 16.f;
		pVertex->m_Pos.y = YPos / 16.f + 1.f / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 1;
		pVertex->m_Tex.v = 1;

		pVertex = &m_aStreamVertices[VertexCount++];
		pVertex->m_Pos.x = XPos / 16.f;
		pVertex->m_Pos.y = YPos / 16.f + 1.f / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 0;
		pVertex->m_Tex.v = 1;

		for(size_t n = 0; n < 4; ++n)
		{
			pVertexBefore[n].m_Pos.x *= 2;
			pVertexBefore[n].m_Pos.x -= 1;
			pVertexBefore[n].m_Pos.y *= 2;
			pVertexBefore[n].m_Pos.y -= 1;
			if(m_Has2DArrayTextures)
			{
				pVertexBefore[n].m_Tex.w = i;
			}
			else
			{
				pVertexBefore[n].m_Tex.w = (i + 0.5f) / 256.f;
			}
		}
	}

	// everything build up, now do the analyze steps
	bool NoError = DoAnalyzeStep(CheckCount, VertexCount, pFakeTexture, SingleImageSize);

	glDeleteTextures(1, &FakeTexture);
	free(pFakeTexture);

	return NoError;
}

bool CCommandProcessorFragment_OpenGL2::Cmd_Init(const SCommand_Init *pCommand)
{
	if(!CCommandProcessorFragment_OpenGL::Cmd_Init(pCommand))
		return false;

	m_pTileProgram = nullptr;
	m_pTileProgramTextured = nullptr;
	m_pPrimitive3DProgram = nullptr;
	m_pPrimitive3DProgramTextured = nullptr;

	m_OpenGLTextureLodBIAS = g_Config.m_GfxGLTextureLODBIAS;

	m_HasShaders = pCommand->m_pCapabilities->m_ShaderSupport;

	bool HasAllFunc = true;
#ifndef BACKEND_AS_OPENGL_ES
	if(m_HasShaders)
	{
		HasAllFunc &= (glUniformMatrix4x2fv != NULL) && (glGenBuffers != NULL);
		HasAllFunc &= (glBindBuffer != NULL) && (glBufferData != NULL);
		HasAllFunc &= (glEnableVertexAttribArray != NULL) && (glVertexAttribPointer != NULL) && (glVertexAttribIPointer != NULL);
		HasAllFunc &= (glDisableVertexAttribArray != NULL) && (glDeleteBuffers != NULL);
		HasAllFunc &= (glUseProgram != NULL) && (glTexImage3D != NULL);
		HasAllFunc &= (glBindAttribLocation != NULL) && (glTexImage3D != NULL);
		HasAllFunc &= (glBufferSubData != NULL) && (glGetUniformLocation != NULL);
		HasAllFunc &= (glUniform1i != NULL) && (glUniform1f != NULL);
		HasAllFunc &= (glUniform1ui != NULL) && (glUniform1i != NULL);
		HasAllFunc &= (glUniform1fv != NULL) && (glUniform2fv != NULL);
		HasAllFunc &= (glUniform4fv != NULL) && (glGetAttachedShaders != NULL);
		HasAllFunc &= (glGetProgramInfoLog != NULL) && (glGetProgramiv != NULL);
		HasAllFunc &= (glLinkProgram != NULL) && (glDetachShader != NULL);
		HasAllFunc &= (glAttachShader != NULL) && (glDeleteProgram != NULL);
		HasAllFunc &= (glCreateProgram != NULL) && (glShaderSource != NULL);
		HasAllFunc &= (glCompileShader != NULL) && (glGetShaderiv != NULL);
		HasAllFunc &= (glGetShaderInfoLog != NULL) && (glDeleteShader != NULL);
		HasAllFunc &= (glCreateShader != NULL);
	}
#endif

	bool AnalysisCorrect = true;
	if(HasAllFunc)
	{
		if(m_HasShaders)
		{
			m_pTileProgram = new CGLSLTileProgram;
			m_pTileProgramTextured = new CGLSLTileProgram;
			m_pBorderTileProgram = new CGLSLTileProgram;
			m_pBorderTileProgramTextured = new CGLSLTileProgram;
			m_pPrimitive3DProgram = new CGLSLPrimitiveProgram;
			m_pPrimitive3DProgramTextured = new CGLSLPrimitiveProgram;

			CGLSLCompiler ShaderCompiler(g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch, m_IsOpenGLES, m_OpenGLTextureLodBIAS / 1000.0f);
			ShaderCompiler.SetHasTextureArray(pCommand->m_pCapabilities->m_2DArrayTextures);

			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_3D);
			{
				CGLSL PrimitiveVertexShader;
				CGLSL PrimitiveFragmentShader;
				PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.vert", GL_VERTEX_SHADER);
				PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.frag", GL_FRAGMENT_SHADER);

				m_pPrimitive3DProgram->CreateProgram();
				m_pPrimitive3DProgram->AddShader(&PrimitiveVertexShader);
				m_pPrimitive3DProgram->AddShader(&PrimitiveFragmentShader);
				m_pPrimitive3DProgram->LinkProgram();

				UseProgram(m_pPrimitive3DProgram);

				m_pPrimitive3DProgram->m_LocPos = m_pPrimitive3DProgram->GetUniformLoc("gPos");
			}

			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_3D);
			{
				CGLSL PrimitiveVertexShader;
				CGLSL PrimitiveFragmentShader;
				ShaderCompiler.AddDefine("TW_TEXTURED", "");
				if(!pCommand->m_pCapabilities->m_2DArrayTextures)
					ShaderCompiler.AddDefine("TW_3D_TEXTURED", "");
				PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.vert", GL_VERTEX_SHADER);
				PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.frag", GL_FRAGMENT_SHADER);
				ShaderCompiler.ClearDefines();

				m_pPrimitive3DProgramTextured->CreateProgram();
				m_pPrimitive3DProgramTextured->AddShader(&PrimitiveVertexShader);
				m_pPrimitive3DProgramTextured->AddShader(&PrimitiveFragmentShader);
				m_pPrimitive3DProgramTextured->LinkProgram();

				UseProgram(m_pPrimitive3DProgramTextured);

				m_pPrimitive3DProgramTextured->m_LocPos = m_pPrimitive3DProgramTextured->GetUniformLoc("gPos");
				m_pPrimitive3DProgramTextured->m_LocTextureSampler = m_pPrimitive3DProgramTextured->GetUniformLoc("gTextureSampler");
			}
			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_3D);
			{
				CGLSL VertexShader;
				CGLSL FragmentShader;
				VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile.vert", GL_VERTEX_SHADER);
				FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile.frag", GL_FRAGMENT_SHADER);

				m_pTileProgram->CreateProgram();
				m_pTileProgram->AddShader(&VertexShader);
				m_pTileProgram->AddShader(&FragmentShader);

				glBindAttribLocation(m_pTileProgram->GetProgramId(), 0, "inVertex");

				m_pTileProgram->LinkProgram();

				UseProgram(m_pTileProgram);

				m_pTileProgram->m_LocPos = m_pTileProgram->GetUniformLoc("gPos");
				m_pTileProgram->m_LocColor = m_pTileProgram->GetUniformLoc("gVertColor");
			}
			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_3D);
			{
				CGLSL VertexShader;
				CGLSL FragmentShader;
				ShaderCompiler.AddDefine("TW_TILE_TEXTURED", "");
				if(!pCommand->m_pCapabilities->m_2DArrayTextures)
					ShaderCompiler.AddDefine("TW_TILE_3D_TEXTURED", "");
				VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile.vert", GL_VERTEX_SHADER);
				FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile.frag", GL_FRAGMENT_SHADER);
				ShaderCompiler.ClearDefines();

				m_pTileProgramTextured->CreateProgram();
				m_pTileProgramTextured->AddShader(&VertexShader);
				m_pTileProgramTextured->AddShader(&FragmentShader);

				glBindAttribLocation(m_pTileProgram->GetProgramId(), 0, "inVertex");
				glBindAttribLocation(m_pTileProgram->GetProgramId(), 1, "inVertexTexCoord");

				m_pTileProgramTextured->LinkProgram();

				UseProgram(m_pTileProgramTextured);

				m_pTileProgramTextured->m_LocPos = m_pTileProgramTextured->GetUniformLoc("gPos");
				m_pTileProgramTextured->m_LocTextureSampler = m_pTileProgramTextured->GetUniformLoc("gTextureSampler");
				m_pTileProgramTextured->m_LocColor = m_pTileProgramTextured->GetUniformLoc("gVertColor");
			}
			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_3D);
			{
				CGLSL VertexShader;
				CGLSL FragmentShader;
				VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile_border.vert", GL_VERTEX_SHADER);
				FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile_border.frag", GL_FRAGMENT_SHADER);
				ShaderCompiler.ClearDefines();

				m_pBorderTileProgram->CreateProgram();
				m_pBorderTileProgram->AddShader(&VertexShader);
				m_pBorderTileProgram->AddShader(&FragmentShader);

				glBindAttribLocation(m_pBorderTileProgram->GetProgramId(), 0, "inVertex");

				m_pBorderTileProgram->LinkProgram();

				UseProgram(m_pBorderTileProgram);

				m_pBorderTileProgram->m_LocPos = m_pBorderTileProgram->GetUniformLoc("gPos");
				m_pBorderTileProgram->m_LocColor = m_pBorderTileProgram->GetUniformLoc("gVertColor");
				m_pBorderTileProgram->m_LocOffset = m_pBorderTileProgram->GetUniformLoc("gOffset");
				m_pBorderTileProgram->m_LocScale = m_pBorderTileProgram->GetUniformLoc("gScale");
			}
			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::GLSL_COMPILER_TEXTURE_REPLACE_TYPE_3D);
			{
				CGLSL VertexShader;
				CGLSL FragmentShader;
				ShaderCompiler.AddDefine("TW_TILE_TEXTURED", "");
				if(!pCommand->m_pCapabilities->m_2DArrayTextures)
					ShaderCompiler.AddDefine("TW_TILE_3D_TEXTURED", "");
				VertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile_border.vert", GL_VERTEX_SHADER);
				FragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/tile_border.frag", GL_FRAGMENT_SHADER);
				ShaderCompiler.ClearDefines();

				m_pBorderTileProgramTextured->CreateProgram();
				m_pBorderTileProgramTextured->AddShader(&VertexShader);
				m_pBorderTileProgramTextured->AddShader(&FragmentShader);

				glBindAttribLocation(m_pBorderTileProgramTextured->GetProgramId(), 0, "inVertex");
				glBindAttribLocation(m_pBorderTileProgramTextured->GetProgramId(), 1, "inVertexTexCoord");

				m_pBorderTileProgramTextured->LinkProgram();

				UseProgram(m_pBorderTileProgramTextured);

				m_pBorderTileProgramTextured->m_LocPos = m_pBorderTileProgramTextured->GetUniformLoc("gPos");
				m_pBorderTileProgramTextured->m_LocTextureSampler = m_pBorderTileProgramTextured->GetUniformLoc("gTextureSampler");
				m_pBorderTileProgramTextured->m_LocColor = m_pBorderTileProgramTextured->GetUniformLoc("gVertColor");
				m_pBorderTileProgramTextured->m_LocOffset = m_pBorderTileProgramTextured->GetUniformLoc("gOffset");
				m_pBorderTileProgramTextured->m_LocScale = m_pBorderTileProgramTextured->GetUniformLoc("gScale");
			}

			glUseProgram(0);
		}

		if(g_Config.m_Gfx3DTextureAnalysisRan == 0 || str_comp(g_Config.m_Gfx3DTextureAnalysisRenderer, pCommand->m_pRendererString) != 0 || str_comp(g_Config.m_Gfx3DTextureAnalysisVersion, pCommand->m_pVersionString) != 0)
		{
			AnalysisCorrect = IsTileMapAnalysisSucceeded();
			if(AnalysisCorrect)
			{
				g_Config.m_Gfx3DTextureAnalysisRan = 1;
				str_copy(g_Config.m_Gfx3DTextureAnalysisRenderer, pCommand->m_pRendererString);
				str_copy(g_Config.m_Gfx3DTextureAnalysisVersion, pCommand->m_pVersionString);
			}
		}
	}

	if(!AnalysisCorrect || !HasAllFunc)
	{
		// downgrade to opengl 1.5
		*pCommand->m_pInitError = -2;
		pCommand->m_pCapabilities->m_ContextMajor = 1;
		pCommand->m_pCapabilities->m_ContextMinor = 5;
		pCommand->m_pCapabilities->m_ContextPatch = 0;

		return false;
	}

	return true;
}

void CCommandProcessorFragment_OpenGL2::Cmd_Shutdown(const SCommand_Shutdown *pCommand)
{
	// TODO: cleanup the OpenGL context too
	delete m_pTileProgram;
	delete m_pTileProgramTextured;
	delete m_pPrimitive3DProgram;
	delete m_pPrimitive3DProgramTextured;
	for(auto &BufferObject : m_vBufferObjectIndices)
		free(BufferObject.m_pData);
}

void CCommandProcessorFragment_OpenGL2::Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand)
{
	if(m_HasShaders)
	{
		CGLSLPrimitiveProgram *pProgram = NULL;
		if(IsTexturedState(pCommand->m_State))
		{
			pProgram = m_pPrimitive3DProgramTextured;
		}
		else
			pProgram = m_pPrimitive3DProgram;

		UseProgram(pProgram);

		SetState(pCommand->m_State, pProgram, true);
	}
	else
	{
		CCommandProcessorFragment_OpenGL::SetState(pCommand->m_State, true);
	}

	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);

	glVertexPointer(2, GL_FLOAT, sizeof(pCommand->m_pVertices[0]), pCommand->m_pVertices);
	glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(pCommand->m_pVertices[0]), (uint8_t *)pCommand->m_pVertices + (ptrdiff_t)(sizeof(vec2)));
	glTexCoordPointer(3, GL_FLOAT, sizeof(pCommand->m_pVertices[0]), (uint8_t *)pCommand->m_pVertices + (ptrdiff_t)(sizeof(vec2) + sizeof(unsigned char) * 4));

	switch(pCommand->m_PrimType)
	{
	case EPrimitiveType::QUADS:
		glDrawArrays(GL_QUADS, 0, pCommand->m_PrimCount * 4);
		break;
	case EPrimitiveType::TRIANGLES:
		glDrawArrays(GL_TRIANGLES, 0, pCommand->m_PrimCount * 3);
		break;
	default:
		dbg_assert_failed("Invalid primitive type: %d", (int)pCommand->m_PrimType);
	};

	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);

	if(m_HasShaders)
	{
		glUseProgram(0);
	}
}

void CCommandProcessorFragment_OpenGL2::Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	const int Index = pCommand->m_BufferIndex;
	// create necessary space
	if((size_t)Index >= m_vBufferObjectIndices.size())
	{
		m_vBufferObjectIndices.resize(Index + 1, 0);
	}

	GLuint VertBufferId = 0;

	glGenBuffers(1, &VertBufferId);
	glBindBuffer(GL_ARRAY_BUFFER, VertBufferId);
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(pCommand->m_DataSize), pUploadData, GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];
	BufferObject.m_BufferObjectId = VertBufferId;
	BufferObject.m_DataSize = pCommand->m_DataSize;
	BufferObject.m_pData = static_cast<uint8_t *>(malloc(pCommand->m_DataSize));
	if(pUploadData)
		mem_copy(BufferObject.m_pData, pUploadData, pCommand->m_DataSize);

	if(pCommand->m_DeletePointer)
		free(pUploadData);
}

void CCommandProcessorFragment_OpenGL2::Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	int Index = pCommand->m_BufferIndex;
	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(pCommand->m_DataSize), pUploadData, GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	BufferObject.m_DataSize = pCommand->m_DataSize;
	free(BufferObject.m_pData);
	BufferObject.m_pData = static_cast<uint8_t *>(malloc(pCommand->m_DataSize));
	if(pUploadData)
		mem_copy(BufferObject.m_pData, pUploadData, pCommand->m_DataSize);

	if(pCommand->m_DeletePointer)
		free(pUploadData);
}

void CCommandProcessorFragment_OpenGL2::Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	int Index = pCommand->m_BufferIndex;
	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);
	glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(pCommand->m_pOffset), (GLsizeiptr)(pCommand->m_DataSize), pUploadData);
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	if(pUploadData)
		mem_copy(BufferObject.m_pData + (ptrdiff_t)pCommand->m_pOffset, pUploadData, pCommand->m_DataSize);

	if(pCommand->m_DeletePointer)
		free(pUploadData);
}

void CCommandProcessorFragment_OpenGL2::Cmd_CopyBufferObject(const CCommandBuffer::SCommand_CopyBufferObject *pCommand)
{
	int WriteIndex = pCommand->m_WriteBufferIndex;
	int ReadIndex = pCommand->m_ReadBufferIndex;

	SBufferObject &ReadBufferObject = m_vBufferObjectIndices[ReadIndex];
	SBufferObject &WriteBufferObject = m_vBufferObjectIndices[WriteIndex];

	mem_copy(WriteBufferObject.m_pData + (ptrdiff_t)pCommand->m_WriteOffset, ReadBufferObject.m_pData + (ptrdiff_t)pCommand->m_ReadOffset, pCommand->m_CopySize);

	glBindBuffer(GL_ARRAY_BUFFER, WriteBufferObject.m_BufferObjectId);
	glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(pCommand->m_WriteOffset), (GLsizeiptr)(pCommand->m_CopySize), WriteBufferObject.m_pData + (ptrdiff_t)pCommand->m_WriteOffset);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void CCommandProcessorFragment_OpenGL2::Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand)
{
	int Index = pCommand->m_BufferIndex;
	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];

	glDeleteBuffers(1, &BufferObject.m_BufferObjectId);

	free(BufferObject.m_pData);
	BufferObject.m_pData = NULL;
}

void CCommandProcessorFragment_OpenGL2::Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand)
{
	const int Index = pCommand->m_BufferContainerIndex;
	// create necessary space
	if((size_t)Index >= m_vBufferContainers.size())
	{
		SBufferContainer Container;
		Container.m_ContainerInfo.m_Stride = 0;
		Container.m_ContainerInfo.m_VertBufferBindingIndex = -1;
		m_vBufferContainers.resize(Index + 1, Container);
	}

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];

	for(size_t i = 0; i < pCommand->m_AttrCount; ++i)
	{
		BufferContainer.m_ContainerInfo.m_vAttributes.push_back(pCommand->m_pAttributes[i]);
	}

	BufferContainer.m_ContainerInfo.m_Stride = pCommand->m_Stride;
	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = pCommand->m_VertBufferBindingIndex;
}

void CCommandProcessorFragment_OpenGL2::Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand)
{
	SBufferContainer &BufferContainer = m_vBufferContainers[pCommand->m_BufferContainerIndex];

	BufferContainer.m_ContainerInfo.m_vAttributes.clear();

	for(size_t i = 0; i < pCommand->m_AttrCount; ++i)
	{
		BufferContainer.m_ContainerInfo.m_vAttributes.push_back(pCommand->m_pAttributes[i]);
	}

	BufferContainer.m_ContainerInfo.m_Stride = pCommand->m_Stride;
	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = pCommand->m_VertBufferBindingIndex;
}

void CCommandProcessorFragment_OpenGL2::Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand)
{
	SBufferContainer &BufferContainer = m_vBufferContainers[pCommand->m_BufferContainerIndex];

	if(pCommand->m_DestroyAllBO)
	{
		int VertBufferId = BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex;
		if(VertBufferId != -1)
		{
			glDeleteBuffers(1, &m_vBufferObjectIndices[VertBufferId].m_BufferObjectId);

			free(m_vBufferObjectIndices[VertBufferId].m_pData);
			m_vBufferObjectIndices[VertBufferId].m_pData = NULL;
		}
	}

	BufferContainer.m_ContainerInfo.m_vAttributes.clear();
}

void CCommandProcessorFragment_OpenGL2::Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand)
{
}

void CCommandProcessorFragment_OpenGL2::Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];

	CGLSLTileProgram *pProgram = NULL;
	if(IsTexturedState(pCommand->m_State))
		pProgram = m_pBorderTileProgramTextured;
	else
		pProgram = m_pBorderTileProgram;
	UseProgram(pProgram);

	SetState(pCommand->m_State, pProgram, true);
	pProgram->SetUniformVec4(pProgram->m_LocColor, 1, (float *)&pCommand->m_Color);

	pProgram->SetUniformVec2(pProgram->m_LocOffset, 1, (float *)&pCommand->m_Offset);
	pProgram->SetUniformVec2(pProgram->m_LocScale, 1, (float *)&pCommand->m_Scale);

	bool IsTextured = BufferContainer.m_ContainerInfo.m_vAttributes.size() == 2;

	SBufferObject &BufferObject = m_vBufferObjectIndices[(size_t)BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex];

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, false, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[0].m_pOffset);
	if(IsTextured)
	{
		glEnableVertexAttribArray(1);
		glVertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[1].m_pOffset);
	}

	size_t RealDrawCount = pCommand->m_DrawNum * 4;
	GLint RealOffset = (GLint)((((size_t)(uintptr_t)(pCommand->m_pIndicesOffset)) / (6 * sizeof(unsigned int))) * 4);
	glDrawArrays(GL_QUADS, RealOffset, RealDrawCount);

	glDisableVertexAttribArray(0);
	if(IsTextured)
		glDisableVertexAttribArray(1);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

void CCommandProcessorFragment_OpenGL2::Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];

	if(pCommand->m_IndicesDrawNum == 0)
	{
		return; // nothing to draw
	}

	CGLSLTileProgram *pProgram = NULL;
	if(IsTexturedState(pCommand->m_State))
	{
		pProgram = m_pTileProgramTextured;
	}
	else
		pProgram = m_pTileProgram;

	UseProgram(pProgram);

	SetState(pCommand->m_State, pProgram, true);
	pProgram->SetUniformVec4(pProgram->m_LocColor, 1, (float *)&pCommand->m_Color);

	bool IsTextured = BufferContainer.m_ContainerInfo.m_vAttributes.size() == 2;

	SBufferObject &BufferObject = m_vBufferObjectIndices[(size_t)BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex];

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, false, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[0].m_pOffset);
	if(IsTextured)
	{
		glEnableVertexAttribArray(1);
		glVertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[1].m_pOffset);
	}

	for(int i = 0; i < pCommand->m_IndicesDrawNum; ++i)
	{
		size_t RealDrawCount = (pCommand->m_pDrawCount[i] / 6) * 4;
		GLint RealOffset = (GLint)((((size_t)(uintptr_t)(pCommand->m_pIndicesOffsets[i])) / (6 * sizeof(unsigned int))) * 4);
		glDrawArrays(GL_QUADS, RealOffset, RealDrawCount);
	}

	glDisableVertexAttribArray(0);
	if(IsTextured)
		glDisableVertexAttribArray(1);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

#undef BACKEND_GL_MODERN_API

#endif

#endif
