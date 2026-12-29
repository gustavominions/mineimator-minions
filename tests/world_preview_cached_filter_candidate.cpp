	RealType res_load_pack_block_preview_buffers(ScopeAny self)
	{
		VarType tex, frames;
		IntType surf;
		tex = null_;
		surf = null_;
		frames = null_;
		VarType filterPrev = global::shader_texture_filter_linear;
		VarType mipPrev = global::shader_texture_filter_mipmap;
		BoolType gpuFilterPrev = gpu_get_tex_filter();
		IntType gpuMipPrev = gpu_get_tex_mip_enable();
		global::shader_texture_filter_mipmap = false;
		draw_texture_start();
		for (IntType size = IntType(0); size < e_block_sheet_static_amount; size++)
		{
			tex = sArr(block_sheet_texture).ValueRef(size);
			if (tex <= IntType(0))
				continue;
			surf = surface_create({ global::minecraft_block_sheet_size[size].Value(X_), global::minecraft_block_sheet_size[size].Value(Y_) });
			surface_set_target(surf);
		{
			global::shader_texture_filter_linear = true;
			gpu_set_tex_filter(true);
			gpu_set_blendmode_ext(bm_one, bm_inv_src_alpha);
			draw_clear_alpha(c_black, 0.0);
			draw_texture_part(tex, IntType(0), IntType(0), IntType(0), IntType(0), texture_width(tex), texture_height(tex), 1.0 / block_size_list.RealValue(size), 1.0 / block_size_list.RealValue(size));
			gpu_set_tex_filter(false);
			gpu_set_blendmode(bm_normal);
		}
			surface_reset_target();
			if (global::load_assets_block_preview_buffer.ValueRef(size) != null_)
				buffer_delete(global::load_assets_block_preview_buffer.ValueRef(size));
			global::load_assets_block_preview_buffer[size] = buffer_create((IntType)(global::minecraft_block_sheet_size[size].Value(X_) * global::minecraft_block_sheet_size[size].Value(Y_) * IntType(4)), buffer_fixed, IntType(4));
			buffer_get_surface(global::load_assets_block_preview_buffer.ValueRef(size), surf, IntType(0));
			surface_free(surf);
		}
		frames = sArr(block_sheet_texture).ValueRef(e_block_sheet_ANIMATED);
		if (frames != null_ && array_length(VarType::CreateRef(frames)) > IntType(0) && frames.Value(IntType(0)) > IntType(0))
		{
			surf = surface_create({ global::minecraft_block_sheet_size[e_block_sheet_ANIMATED].Value(X_), global::minecraft_block_sheet_size[e_block_sheet_ANIMATED].Value(Y_) });
			surface_set_target(surf);
		{
			global::shader_texture_filter_linear = false;
			gpu_set_tex_filter(false);
			draw_clear_alpha(c_black, 0.0);
			draw_texture_part(frames.Value(IntType(0)), IntType(0), IntType(0), IntType(0), IntType(0), texture_width(frames.Value(IntType(0))), texture_height(frames.Value(IntType(0))), 1.0 / block_size_, 1.0 / block_size_);
		}
			surface_reset_target();
			if (global::load_assets_block_preview_ani_buffer != null_)
				buffer_delete(global::load_assets_block_preview_ani_buffer);
			global::load_assets_block_preview_ani_buffer = buffer_create((IntType)(global::minecraft_block_sheet_size[e_block_sheet_ANIMATED].Value(X_) * global::minecraft_block_sheet_size[e_block_sheet_ANIMATED].Value(Y_) * IntType(4)), buffer_fixed, IntType(4));
			buffer_get_surface(global::load_assets_block_preview_ani_buffer, surf, IntType(0));
			surface_free(surf);
		}
		draw_texture_done();
		global::shader_texture_filter_linear = filterPrev;
		global::shader_texture_filter_mipmap = mipPrev;
		gpu_set_tex_filter(gpuFilterPrev);
		gpu_set_tex_mip_enable(gpuMipPrev);
		return IntType(0);
	}
	