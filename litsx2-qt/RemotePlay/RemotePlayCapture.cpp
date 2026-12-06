// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "RemotePlay/RemotePlayCapture.h"

#include <QtCore/QBuffer>
#include <QtCore/QImage>
#include <QtGui/QImageWriter>

#include <algorithm>
#include <chrono>

static bool HasJpegEncoder()
{
	const QList<QByteArray> formats = QImageWriter::supportedImageFormats();
	return formats.contains(QByteArrayLiteral("jpeg")) || formats.contains(QByteArrayLiteral("jpg"));
}

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr int MAX_FRAME_WIDTH = 1280;
	constexpr int MAX_FRAME_HEIGHT = 720;
	constexpr int JPEG_QUALITY = 75;
	constexpr int MAX_FRAMES_PER_SECOND = 30;

	QString HResultToString(HRESULT hr)
	{
		return QStringLiteral("0x%1")
			.arg(static_cast<qulonglong>(static_cast<unsigned long>(hr)), 8, 16, QLatin1Char('0'));
	}

	QImage::Format GetQImageFormat(DXGI_FORMAT format)
	{
		switch (format)
		{
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
				return QImage::Format_RGB32;

			case DXGI_FORMAT_R10G10B10A2_UNORM:
				return QImage::Format_BGR30;

			default:
				return QImage::Format_Invalid;
		}
	}

	bool FindOutputForWindow(IDXGIFactory1* factory, HWND hwnd, ComPtr<IDXGIAdapter1>* out_adapter,
		ComPtr<IDXGIOutput1>* out_output, RECT* out_output_rect)
	{
		RECT window_rect = {};
		if (!GetWindowRect(hwnd, &window_rect))
			return false;

		const POINT center = {(window_rect.left + window_rect.right) / 2, (window_rect.top + window_rect.bottom) / 2};

		for (UINT adapter_index = 0;; adapter_index++)
		{
			ComPtr<IDXGIAdapter1> adapter;
			if (factory->EnumAdapters1(adapter_index, adapter.GetAddressOf()) != S_OK)
				break;

			for (UINT output_index = 0;; output_index++)
			{
				ComPtr<IDXGIOutput> output;
				if (adapter->EnumOutputs(output_index, output.GetAddressOf()) != S_OK)
					break;

				DXGI_OUTPUT_DESC desc = {};
				if (FAILED(output->GetDesc(&desc)))
					continue;

				const RECT& rect = desc.DesktopCoordinates;
				if (center.x < rect.left || center.x >= rect.right || center.y < rect.top || center.y >= rect.bottom)
					continue;

				ComPtr<IDXGIOutput1> output1;
				if (FAILED(output.As(&output1)))
					return false;

				*out_adapter = adapter;
				*out_output = output1;
				*out_output_rect = rect;
				return true;
			}
		}

		return false;
	}

	bool CreateDuplication(HWND hwnd, ComPtr<ID3D11Device>* device, ComPtr<ID3D11DeviceContext>* context,
		ComPtr<IDXGIOutputDuplication>* duplication, RECT* output_rect, QString* error)
	{
		ComPtr<IDXGIFactory1> factory;
		HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));
		if (FAILED(hr))
		{
			*error = QStringLiteral("CreateDXGIFactory1 failed (%1).").arg(HResultToString(hr));
			return false;
		}

		ComPtr<IDXGIAdapter1> adapter;
		ComPtr<IDXGIOutput1> output;
		if (!FindOutputForWindow(factory.Get(), hwnd, &adapter, &output, output_rect))
		{
			*error = QStringLiteral("The game window is not on any attached display. It has to be visible on screen.");
			return false;
		}

		device->Reset();
		context->Reset();
		hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
			device->GetAddressOf(), nullptr, context->GetAddressOf());
		if (FAILED(hr))
		{
			*error = QStringLiteral("D3D11CreateDevice failed (%1).").arg(HResultToString(hr));
			return false;
		}

		duplication->Reset();
		hr = output->DuplicateOutput(device->Get(), duplication->GetAddressOf());
		if (FAILED(hr))
		{
			if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE)
			{
				*error = QStringLiteral("Desktop Duplication is not available. Close other screen capture or "
										"streaming applications and try again.");
			}
			else
			{
				*error = QStringLiteral("DuplicateOutput failed (%1).").arg(HResultToString(hr));
			}
			return false;
		}

		return true;
	}

	bool EnsureStagingTexture(ID3D11Device* device, ComPtr<ID3D11Texture2D>* texture, UINT width, UINT height,
		DXGI_FORMAT format)
	{
		D3D11_TEXTURE2D_DESC desc = {};
		if (*texture)
		{
			(*texture)->GetDesc(&desc);
			if (desc.Width == width && desc.Height == height && desc.Format == format)
				return true;
		}

		D3D11_TEXTURE2D_DESC new_desc = {};
		new_desc.Width = width;
		new_desc.Height = height;
		new_desc.MipLevels = 1;
		new_desc.ArraySize = 1;
		new_desc.Format = format;
		new_desc.SampleDesc.Count = 1;
		new_desc.Usage = D3D11_USAGE_STAGING;
		new_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

		texture->Reset();
		return SUCCEEDED(device->CreateTexture2D(&new_desc, nullptr, texture->GetAddressOf()));
	}
} // namespace

#endif

RemotePlayCapture::RemotePlayCapture() = default;

RemotePlayCapture::~RemotePlayCapture()
{
	Stop();
}

bool RemotePlayCapture::IsSupported()
{
#if defined(_WIN32)
	return true;
#else
	return false;
#endif
}

bool RemotePlayCapture::Start(quintptr window_handle, QString* error)
{
	Stop();

	if (!IsSupported())
	{
		if (error)
			*error = QStringLiteral("Video capture is only supported on Windows.");
		return false;
	}

	if (window_handle == 0)
	{
		if (error)
			*error = QStringLiteral("There is no render window to capture yet. Start a game first.");
		return false;
	}

	if (!HasJpegEncoder())
	{
		if (error)
			*error = QStringLiteral("Qt's JPEG image plugin is not available, so the video cannot be encoded.");
		return false;
	}

	{
		std::lock_guard<std::mutex> lock(m_frame_mutex);
		m_last_error.clear();
	}

	{
		std::lock_guard<std::mutex> lock(m_start_mutex);
		m_start_completed = false;
		m_start_success = false;
		m_start_error.clear();
	}

	m_stop_requested.store(false, std::memory_order_relaxed);
	m_thread = std::thread(&RemotePlayCapture::ThreadEntry, this, window_handle);

	std::unique_lock<std::mutex> lock(m_start_mutex);
	if (!m_start_cv.wait_for(lock, std::chrono::seconds(5), [this]() { return m_start_completed; }))
	{
		lock.unlock();
		Stop();
		if (error)
			*error = QStringLiteral("Timed out while starting video capture.");
		return false;
	}

	if (!m_start_success)
	{
		const QString start_error = m_start_error;
		lock.unlock();
		Stop();
		if (error)
			*error = start_error;
		return false;
	}

	return true;
}

void RemotePlayCapture::Stop()
{
	m_stop_requested.store(true, std::memory_order_relaxed);
	if (m_thread.joinable())
		m_thread.join();

	m_running.store(false, std::memory_order_relaxed);

	std::lock_guard<std::mutex> lock(m_frame_mutex);
	m_frame.clear();
	m_frame_sequence = 0;
	m_last_error.clear();
}

QString RemotePlayCapture::LastError()
{
	std::lock_guard<std::mutex> lock(m_frame_mutex);
	return m_last_error;
}

bool RemotePlayCapture::GetLatestFrame(QByteArray* data, quint64* sequence)
{
	std::lock_guard<std::mutex> lock(m_frame_mutex);
	if (m_frame.isEmpty() || m_frame_sequence == *sequence)
		return false;

	*data = m_frame;
	*sequence = m_frame_sequence;
	return true;
}

void RemotePlayCapture::PublishFrame(const QByteArray& jpeg)
{
	std::lock_guard<std::mutex> lock(m_frame_mutex);
	m_frame = jpeg;
	m_frame_sequence++;
}

void RemotePlayCapture::SetError(const QString& error)
{
	std::lock_guard<std::mutex> lock(m_frame_mutex);
	m_last_error = error;
}

void RemotePlayCapture::ReportStartResult(bool success, const QString& error)
{
	std::lock_guard<std::mutex> lock(m_start_mutex);
	m_start_completed = true;
	m_start_success = success;
	m_start_error = error;
	m_start_cv.notify_all();
}

void RemotePlayCapture::ThreadEntry(quintptr window_handle)
{
#if defined(_WIN32)
	const HWND hwnd = reinterpret_cast<HWND>(window_handle);

	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<IDXGIOutputDuplication> duplication;
	RECT output_rect = {};
	QString error;

	if (!CreateDuplication(hwnd, &device, &context, &duplication, &output_rect, &error))
	{
		ReportStartResult(false, error);
		return;
	}

	ReportStartResult(true, QString());
	m_running.store(true, std::memory_order_relaxed);

	ComPtr<ID3D11Texture2D> staging_texture;
	const auto frame_interval = std::chrono::microseconds(1000000 / MAX_FRAMES_PER_SECOND);

	while (!m_stop_requested.load(std::memory_order_relaxed))
	{
		DXGI_OUTDUPL_FRAME_INFO frame_info = {};
		ComPtr<IDXGIResource> resource;
		HRESULT hr = duplication->AcquireNextFrame(100, &frame_info, resource.GetAddressOf());

		if (hr == DXGI_ERROR_WAIT_TIMEOUT)
			continue;

		if (hr == DXGI_ERROR_ACCESS_LOST)
		{
			duplication.Reset();
			staging_texture.Reset();
			std::this_thread::sleep_for(std::chrono::milliseconds(500));
			if (m_stop_requested.load(std::memory_order_relaxed))
				break;

			if (!CreateDuplication(hwnd, &device, &context, &duplication, &output_rect, &error))
			{
				SetError(error);
				break;
			}
			continue;
		}

		if (FAILED(hr))
		{
			SetError(QStringLiteral("AcquireNextFrame failed (%1).").arg(HResultToString(hr)));
			break;
		}

		ComPtr<ID3D11Texture2D> frame_texture;
		if (FAILED(resource.As(&frame_texture)))
		{
			duplication->ReleaseFrame();
			continue;
		}

		const auto frame_start = std::chrono::steady_clock::now();

		// Desktop Duplication also reports frames which only contain pointer updates.
		if (frame_info.LastPresentTime.QuadPart == 0)
		{
			duplication->ReleaseFrame();
			continue;
		}

		D3D11_TEXTURE2D_DESC frame_desc = {};
		frame_texture->GetDesc(&frame_desc);

		const QImage::Format image_format = GetQImageFormat(frame_desc.Format);
		if (image_format == QImage::Format_Invalid)
		{
			duplication->ReleaseFrame();
			SetError(QStringLiteral("Unsupported desktop format %1.").arg(static_cast<int>(frame_desc.Format)));
			break;
		}

		RECT client_rect = {};
		POINT client_origin = {0, 0};
		if (!GetClientRect(hwnd, &client_rect) || !ClientToScreen(hwnd, &client_origin))
		{
			duplication->ReleaseFrame();
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			continue;
		}

		int width = client_rect.right - client_rect.left;
		int height = client_rect.bottom - client_rect.top;
		if (width <= 0 || height <= 0)
		{
			duplication->ReleaseFrame();
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			continue;
		}

		int x = client_origin.x - output_rect.left;
		int y = client_origin.y - output_rect.top;
		if (x < 0)
		{
			width += x;
			x = 0;
		}
		if (y < 0)
		{
			height += y;
			y = 0;
		}

		width = std::min<int>(width, static_cast<int>(frame_desc.Width) - x);
		height = std::min<int>(height, static_cast<int>(frame_desc.Height) - y);
		if (width <= 0 || height <= 0)
		{
			duplication->ReleaseFrame();
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			continue;
		}

		if (!EnsureStagingTexture(device.Get(), &staging_texture, static_cast<UINT>(width), static_cast<UINT>(height),
				frame_desc.Format))
		{
			duplication->ReleaseFrame();
			SetError(QStringLiteral("Failed to create the staging texture."));
			break;
		}

		const D3D11_BOX source_box = {static_cast<UINT>(x), static_cast<UINT>(y), 0,
			static_cast<UINT>(x + width), static_cast<UINT>(y + height), 1};
		context->CopySubresourceRegion(staging_texture.Get(), 0, 0, 0, 0, frame_texture.Get(), 0, &source_box);
		duplication->ReleaseFrame();

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(context->Map(staging_texture.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
		{
			SetError(QStringLiteral("Failed to map the captured frame."));
			break;
		}

		const double scale = std::min(1.0,
			std::min(static_cast<double>(MAX_FRAME_WIDTH) / width, static_cast<double>(MAX_FRAME_HEIGHT) / height));
		const int output_width = std::max(1, static_cast<int>(width * scale));
		const int output_height = std::max(1, static_cast<int>(height * scale));

		QImage scaled;
		{
			const QImage frame(static_cast<const uchar*>(mapped.pData), width, height,
				static_cast<int>(mapped.RowPitch), image_format);
			// copy() so that the image no longer references the mapped staging texture.
			scaled = frame.scaled(output_width, output_height, Qt::IgnoreAspectRatio, Qt::FastTransformation).copy();
		}

		context->Unmap(staging_texture.Get(), 0);

		QByteArray jpeg;
		QBuffer buffer(&jpeg);
		buffer.open(QIODevice::WriteOnly);
		if (scaled.save(&buffer, "JPG", JPEG_QUALITY))
			PublishFrame(jpeg);

		const auto elapsed = std::chrono::steady_clock::now() - frame_start;
		if (elapsed < frame_interval)
			std::this_thread::sleep_for(frame_interval - elapsed);
	}
#else
	const QString error = QStringLiteral("Video capture is only supported on Windows.");
	(void)window_handle;
	ReportStartResult(false, error);
#endif

	m_running.store(false, std::memory_order_relaxed);
}
