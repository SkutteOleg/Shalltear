#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/RHITypes.h"

namespace Shalltear::RHI {

	class CommandAudit {
	public:
		virtual ~CommandAudit() = default;

		virtual void Breadcrumb(const char* name) = 0;
		virtual void BeginRenderPass(const RenderPassDesc& desc) = 0;
		virtual void Resolve(TextureHandle source, TextureHandle destination) = 0;
		virtual void SetScissor(const RectI&) {}
	};

	SHALLTEAR_CORE_API void SetCommandAudit(CommandAudit* audit);

} // namespace Shalltear::RHI
