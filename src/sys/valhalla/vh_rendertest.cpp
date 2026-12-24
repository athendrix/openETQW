// SPDX-License-Identifier: GPL-3.0-or-later
//
// "+set vh_renderTest 1": when the game can't start (there is no retail data), draw a test
// scene instead of leaving, so the way from the renderer to WebGPU can be checked anywhere.
// valhalla/test_render.sh runs it; its materials are in valhalla/test/base.

#include "../../framework/precompiled.h"
#pragma hdrstop

#include "../../renderer/DeviceContext.h"
#include "../../renderer/ModelManager.h"
#include "../../renderer/RenderWorld.h"
#include "sys_render.h"
#include "vh_public.h"

static idCVar vh_renderTest( "vh_renderTest", "0", CVAR_BOOL | CVAR_RENDERER | CVAR_INIT, "draw a test scene when the game can't start" );
idCVar vh_loadTest( "vh_loadTest", "0", CVAR_SYSTEM | CVAR_INTEGER, "open a file this many times in one frame of the render test, as a long map load does" );

namespace {

idRenderWorld* world = NULL;
qhandle_t boxHandle = -1;
renderEntity_t box;
int frames = 0;

// an axis-aligned box, faces outward
idRenderModel* MakeBox( const char* name, const idVec3& half, const char* material, float repeat ) {
	idRenderModel* model = renderModelManager->AllocModel();
	model->InitEmpty( name );
	srfTriangles_t* tri = model->AllocSurfaceTriangles( 24, 36 );
	for ( int face = 0; face < 6; face++ ) {
		const int axis = face >> 1;
		idVec3 normal( 0.0f, 0.0f, 0.0f ), u( 0.0f, 0.0f, 0.0f ), v;
		normal[ axis ] = ( face & 1 ) != 0 ? -1.0f : 1.0f;
		u[ ( axis + 1 ) % 3 ] = 1.0f;
		v = normal.Cross( u );
		for ( int corner = 0; corner < 4; corner++ ) {
			const float s = ( corner == 1 || corner == 2 ) ? 1.0f : 0.0f;
			const float t = corner >= 2 ? 1.0f : 0.0f;
			const idVec3 at = normal + u * ( s * 2.0f - 1.0f ) + v * ( t * 2.0f - 1.0f );
			idDrawVert& vert = tri->verts[ face * 4 + corner ];
			vert.Clear();
			vert.xyz.Set( at.x * half.x, at.y * half.y, at.z * half.z );
			vert.SetST( s * repeat, t * repeat );
			vert.SetNormal( normal );
			vert.SetTangent( u );
			vert.SetBiTangent( v );
			vert.SetColor( 0xffffffff );
		}
		static const int order[ 6 ] = { 0, 2, 1, 0, 3, 2 };	// clockwise from outside
		for ( int i = 0; i < 6; i++ ) {
			tri->indexes[ face * 6 + i ] = face * 4 + order[ i ];
		}
	}
	tri->numVerts = 24;
	tri->numIndexes = 36;
	tri->bounds = idBounds( -half, half );
	modelSurface_t surface;
	surface.id = 0;
	surface.material = declHolder.FindMaterial( material, true );
	surface.geometry = tri;
	model->AddSurface( surface );
	model->FinishSurfaces();
	return model;
}

// The menus build their text with these formats; test_render.sh looks for the line this prints.
void TextTest( void ) {
	wchar_t wide[ 64 ];
	char narrow[ 64 ];
	idWStr::snPrintf( wide, 64, L"%hs\t%-6hs|%hc%%hs", "valley", "ab", 'c' );
	bool ok = idWStr::Cmp( wide, L"valley\tab    |c%hs" ) == 0;
	idWStr::snPrintf( wide, 64, L"caf\u00e9 %ls %i", L"\u2122", 5 );
	ok = ok && idWStr::Cmp( wide, L"caf\u00e9 \u2122 5" ) == 0;
	ok = ok && idWStr::Cmp( va( L"%hs", "sewer" ), L"sewer" ) == 0;
	idStr::snPrintf( narrow, sizeof( narrow ), "%hs %.2hs", "valley", "sewer" );
	ok = ok && idStr::Cmp( narrow, "valley se" ) == 0;
	common->Printf( "text test: %s\n", ok ? "ok" : "failed" );
}

void Setup( void ) {
	TextTest();
	world = renderSystem->AllocRenderWorld();
	world->InitFromMap( "maps/vhtest" );		// one area with the floor: entities shadow only the world

	memset( &box, 0, sizeof( box ) );
	box.hModel = MakeBox( "_vhTestBox", idVec3( 32.0f, 32.0f, 32.0f ), "textures/vhtest/box", 1.0f );
	box.axis = mat3_identity;
	box.origin.Set( 0.0f, 0.0f, 48.0f );
	box.bounds = box.hModel->Bounds();
	boxHandle = world->AddEntityDef( &box );

	renderLight_t light;
	memset( &light, 0, sizeof( light ) );
	light.axis = mat3_identity;
	light.origin.Set( -90.0f, 130.0f, 190.0f );
	light.flags.pointLight = true;
	light.lightRadius.Set( 500.0f, 500.0f, 500.0f );
	light.material = declHolder.FindMaterial( "lights/vhtest", true );
	for ( int i = 0; i < 4; i++ ) {
		light.shaderParms[ i ] = 1.0f;
	}
	world->AddLightDef( &light );
}

} // namespace

bool VH_RenderTestWanted( void ) {
	return vh_renderTest.GetBool() && renderSystem != NULL && deviceContext != NULL && sys3D->GetGameWindow() != NULL;
}

void VH_RenderTestFrame( void ) {
	if ( frames == 2 && vh_loadTest.GetInteger() > 0 ) {
		int opened = 0;
		for ( int i = 0; i < vh_loadTest.GetInteger(); i++ ) {
			idFile* file = fileSystem->OpenFileRead( "maps/vhtest.procb" );
			opened += file != NULL ? 1 : 0;
			fileSystem->CloseFile( file );
		}
		common->Printf( "load test: opened %d times\n", opened );
	}
	if ( world == NULL ) {
		Setup();
	}
	box.axis = idAngles( 0.0f, 25.0f + frames, 0.0f ).ToMat3();
	world->UpdateEntityDef( boxHandle, &box );

	const glimpParms_t& parms = sys3D->GetGameWindowParms();
	renderSystem->BeginFrame( parms.width, parms.height );

	renderView_t view;
	memset( &view, 0, sizeof( view ) );
	view.width = SCREEN_WIDTH;
	view.height = SCREEN_HEIGHT;
	view.fov_x = 70.0f;
	view.fov_y = 43.0f;
	view.vieworg.Set( -260.0f, 40.0f, 150.0f );
	view.viewaxis = idAngles( 24.0f, -9.0f, 0.0f ).ToMat3();
	view.lastViewOrg = view.vieworg;
	view.lastViewAxis = view.viewaxis;
	view.time = Sys_Milliseconds();
	for ( int i = 0; i < 4; i++ ) {
		view.shaderParms[ i ] = 1.0f;
	}
	world->RenderScene( &view );

	// red, green and blue squares from the left along the top, on a half-transparent bar
	const idMaterial* white = declHolder.FindMaterial( "_white", true );
	deviceContext->BeginEmitFullScreen();
	deviceContext->SetColor( idVec4( 0.0f, 0.0f, 0.0f, 0.5f ) );
	deviceContext->DrawRect( 0.0f, 0.0f, 400.0f, 60.0f, 0.0f, 0.0f, 1.0f, 1.0f, white );
	for ( int i = 0; i < 3; i++ ) {
		deviceContext->SetColor( idVec4( i == 0, i == 1, i == 2, 1.0f ) );
		deviceContext->DrawRect( 10.0f + i * 50.0f, 10.0f, 40.0f, 40.0f, 0.0f, 0.0f, 1.0f, 1.0f, white );
	}
	deviceContext->End();
	renderSystem->EndFrame();
	frames++;
}
