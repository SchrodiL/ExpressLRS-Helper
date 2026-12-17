#include "ota_wifi.h"

#include <errno.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_wifi.h"

static const char *TAG = "ota_wifi";

static bool s_inited;
static bool s_running;
static volatile bool s_dns_started;
static volatile bool s_dns_stop;
static esp_netif_t *s_netif;
static httpd_handle_t s_httpd;

// Answer every A query with the hotspot address so the captive-portal
// probes (connectivitycheck.gstatic.com, www.msftconnecttest.com,
// captive.apple.com) resolve to this device and reach the HTTP server.
static void dns_task(void *arg)
{
	(void)arg;
	int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0) {
		ESP_LOGE(TAG, "dns socket: errno %d", errno);
		s_dns_started = false;
		vTaskDelete(NULL);
		return;
	}
	struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_port = htons(53),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};
	if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		ESP_LOGE(TAG, "dns bind: errno %d", errno);
		close(sock);
		s_dns_started = false;
		vTaskDelete(NULL);
		return;
	}
	// Short timeout so ota_wifi_stop() can retire this task and free its
	// stack/socket without waiting a full second.
	struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };
	setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	ESP_LOGI(TAG, "dns hijack listening on udp/53");

	uint8_t buf[512];
	while (!s_dns_stop) {
		struct sockaddr_in src;
		socklen_t slen = sizeof(src);
		int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&src,
		                 &slen);
		if (s_dns_stop) {
			break;
		}
		if (n < 12 || (buf[2] & 0x80)) {
			continue; /* timeout or a response, not a query */
		}
		if (((buf[4] << 8) | buf[5]) != 1) {
			continue; /* one question only */
		}
		int i = 12;
		while (i < n && buf[i] != 0) {
			if (buf[i] >= 64) {
				break; /* compression pointer or bad label */
			}
			i += buf[i] + 1;
		}
		if (i >= n || buf[i] != 0 || i + 5 > n) {
			continue;
		}
		static const uint8_t ans[16] = {
			0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
			0x00, 0x3C, 0x00, 0x04, 10, 0, 0, 1,
		};
		uint16_t qtype = (uint16_t)((buf[i + 1] << 8) | buf[i + 2]);
		uint16_t qclass = (uint16_t)((buf[i + 3] << 8) | buf[i + 4]);
		int len = i + 5;
		bool answer = (qtype == 1 && qclass == 1);
		// A maximum-size query leaves no room for the 16-byte answer in
		// buf[512]; answer only when it fits (otherwise return NOERROR/0).
		if (answer && len + (int)sizeof(ans) > (int)sizeof(buf)) {
			answer = false;
		}

		buf[2] = (uint8_t)(0x84 | (buf[2] & 0x01)); /* QR + AA, copy RD */
		buf[3] = 0;
		buf[6] = 0;
		buf[7] = answer ? 1 : 0;
		buf[8] = 0;
		buf[9] = 0;
		buf[10] = 0;
		buf[11] = 0;
		if (answer) {
			memcpy(buf + len, ans, sizeof(ans));
			len += (int)sizeof(ans);
		}
		sendto(sock, buf, len, 0, (struct sockaddr *)&src, slen);
	}
	close(sock);
	s_dns_started = false;
	vTaskDelete(NULL);
}

// One-shot check that the hijack answers: query our own AP address through
// the socket stack and look for the A record we are supposed to return.
static void dns_selftest_task(void *arg)
{
	(void)arg;
	vTaskDelay(pdMS_TO_TICKS(1500));
	int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s < 0) {
		ESP_LOGE(TAG, "dns selftest: socket errno %d", errno);
		vTaskDelete(NULL);
		return;
	}
	static const uint8_t q[] = {
		0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x0b, 'e', 'l', 'r', 's', '-', 'h', 'e', 'l', 'p', 'e', 'r',
		0x05, 'l', 'o', 'c', 'a', 'l', 0x00, 0x00, 0x01, 0x00, 0x01,
	};
	struct sockaddr_in dst = { .sin_family = AF_INET, .sin_port = htons(53) };
	esp_netif_str_to_ip4(OTA_WIFI_ADDR, (esp_ip4_addr_t *)&dst.sin_addr);
	bool ok = false;
	for (int tries = 0; tries < 3 && !ok; tries++) {
		sendto(s, q, sizeof(q), 0, (struct sockaddr *)&dst, sizeof(dst));
		fd_set rfds;
		FD_ZERO(&rfds);
		FD_SET(s, &rfds);
		struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
		if (select(s + 1, &rfds, NULL, NULL, &tv) > 0) {
			uint8_t rbuf[256];
			struct sockaddr_in src;
			socklen_t slen = sizeof(src);
			int n = recvfrom(s, rbuf, sizeof(rbuf), 0,
			                 (struct sockaddr *)&src, &slen);
			if (n >= 16 && (rbuf[2] & 0x80) &&
			    ((rbuf[6] << 8) | rbuf[7]) >= 1 &&
			    rbuf[n - 4] == 10 && rbuf[n - 3] == 0 &&
			    rbuf[n - 2] == 0 && rbuf[n - 1] == 1) {
				ok = true;
			}
		}
		if (!ok) {
			vTaskDelay(pdMS_TO_TICKS(500));
		}
	}
	ESP_LOGI(TAG, "dns selftest %s", ok ? "ok (10.0.0.1)" : "FAILED");
	close(s);
	vTaskDelete(NULL);
}

// The AP netif comes up on the IDF default 192.168.4.1; move it to the
// short module-style address once the interface is up, then restart the
// DHCP server so its lease pool matches the new subnet. Doing this before
// the interface starts leaves the pool on the old subnet and clients never
// complete DHCP.
static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id,
                               void *data)
{
	(void)arg;
	(void)data;
	if (base != WIFI_EVENT || id != WIFI_EVENT_AP_START || !s_netif) {
		return;
	}
	esp_netif_ip_info_t ip = {0};
	esp_netif_dhcps_stop(s_netif);
	esp_netif_str_to_ip4(OTA_WIFI_ADDR, &ip.ip);
	esp_netif_str_to_ip4(OTA_WIFI_ADDR, &ip.gw);
	esp_netif_str_to_ip4("255.255.255.0", &ip.netmask);
	esp_err_t err = esp_netif_set_ip_info(s_netif, &ip);
	esp_err_t herr = esp_netif_dhcps_start(s_netif);
	ESP_LOGI(TAG, "AP address %s (%s), dhcps %s", OTA_WIFI_ADDR,
	         esp_err_to_name(err), esp_err_to_name(herr));
	if (!s_dns_started) {
		s_dns_stop = false;
		s_dns_started = true;
		if (xTaskCreate(dns_task, "dns", 3072, NULL, 3, NULL) == pdPASS) {
			xTaskCreate(dns_selftest_task, "dns_test", 3072, NULL, 2, NULL);
		} else {
			s_dns_started = false;
		}
	}
}

static volatile bool s_busy;
static volatile bool s_done;
static volatile bool s_failed;
static volatile uint32_t s_written;
static volatile int32_t s_total;
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;

static void ota_set_busy(bool busy)
{
	portENTER_CRITICAL(&s_state_lock);
	s_busy = busy;
	portEXIT_CRITICAL(&s_state_lock);
}

static uint8_t s_buf[4096];

// Embedded at build time: ota_page.html and rog.otf (EMBED_FILES).
extern const uint8_t ota_page_start[] asm("_binary_ota_page_html_start");
extern const uint8_t ota_page_end[] asm("_binary_ota_page_html_end");
extern const uint8_t rog_font_start[] asm("_binary_rog_otf_start");
extern const uint8_t rog_font_end[] asm("_binary_rog_otf_end");

// ExpressLRS redirects probe requests whose Host is a domain, and only
// serves the page when the browser is already on the AP address.
static bool host_is_ip(httpd_req_t *req)
{
	char host[64];
	if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) !=
	    ESP_OK) {
		return false;
	}
	char *colon = strchr(host, ':');
	if (colon) {
		*colon = 0;
	}
	if (strcmp(host, "elrs-helper.local") == 0) {
		return true;
	}
	bool digits = false;
	for (const char *p = host; *p; ++p) {
		if (*p == '.') {
			continue;
		}
		if (*p < '0' || *p > '9') {
			return false;
		}
		digits = true;
	}
	return digits;
}

static esp_err_t redirect_to_root(httpd_req_t *req)
{
	httpd_resp_set_status(req, "302 Found");
	httpd_resp_set_hdr(req, "Location", "http://" OTA_WIFI_ADDR "/");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, "Redirect to captive portal",
	                       HTTPD_RESP_USE_STRLEN);
}

static esp_err_t page_get(httpd_req_t *req)
{
	if (!host_is_ip(req)) {
		return redirect_to_root(req);
	}
	httpd_resp_set_type(req, "text/html");
	return httpd_resp_send(req, (const char *)ota_page_start,
	                       (ssize_t)(ota_page_end - ota_page_start));
}

static esp_err_t font_get(httpd_req_t *req)
{
	httpd_resp_set_type(req, "font/otf");
	httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=86400");
	return httpd_resp_send(req, (const char *)rog_font_start,
	                       (ssize_t)(rog_font_end - rog_font_start));
}

static esp_err_t error_404(httpd_req_t *req, httpd_err_code_t err)
{
	(void)err;
	if (!host_is_ip(req)) {
		return redirect_to_root(req);
	}
	httpd_resp_set_status(req, "404 Not Found");
	return httpd_resp_send(req, "Not found", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t connecttest_get(httpd_req_t *req)
{
	// Windows 11 workaround, same as ExpressLRS: send the NCSI probe to a
	// non-Microsoft host so Windows marks the network as a captive portal.
	httpd_resp_set_status(req, "302 Found");
	httpd_resp_set_hdr(req, "Location", "http://logout.net");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, NULL, 0);
}

static esp_err_t wpad_get(httpd_req_t *req)
{
	// A plain 404 stops Windows 10 from probing this in a loop.
	httpd_resp_set_status(req, "404 Not Found");
	return httpd_resp_send(req, NULL, 0);
}

static esp_err_t success_get(httpd_req_t *req)
{
	return httpd_resp_send(req, "Success", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t update_post(httpd_req_t *req)
{
	// Claim the upload slot atomically: each HTTP session runs in its own
	// task, so two simultaneous POSTs must not both pass the busy check.
	bool busy;
	portENTER_CRITICAL(&s_state_lock);
	busy = s_busy;
	if (!busy) {
		s_busy = true;
	}
	portEXIT_CRITICAL(&s_state_lock);
	if (busy) {
		httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "busy");
		return ESP_FAIL;
	}

	const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
	if (!part) {
		ota_set_busy(false);
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
		                    "no OTA partition");
		return ESP_FAIL;
	}

	s_failed = false;
	s_done = false;
	s_written = 0;
	s_total = req->content_len > 0 ? (int32_t)req->content_len : -1;

	esp_ota_handle_t handle = 0;
	esp_err_t err = esp_ota_begin(
	    part,
	    req->content_len > 0 ? (size_t)req->content_len : OTA_SIZE_UNKNOWN,
	    &handle);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_ota_begin: %s", esp_err_to_name(err));
		s_failed = true;
		ota_set_busy(false);
		httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
		                    "ota begin failed");
		return ESP_FAIL;
	}

	int timeouts = 0;
	while (1) {
		int r = httpd_req_recv(req, (char *)s_buf, sizeof(s_buf));
		if (r == HTTPD_SOCK_ERR_TIMEOUT) {
			if (++timeouts > 20) {
				err = ESP_FAIL;
				break;
			}
			continue;
		}
		if (r <= 0) {
			// r == 0 means the client closed the connection before sending
			// the whole content_len; that is a truncated upload, not success.
			err = ESP_FAIL;
			break;
		}
		timeouts = 0;
		err = esp_ota_write(handle, s_buf, (size_t)r);
		if (err != ESP_OK) {
			ESP_LOGE(TAG, "esp_ota_write: %s", esp_err_to_name(err));
			break;
		}
		s_written += (uint32_t)r;
	}

	if (err == ESP_OK && req->content_len > 0 &&
	    (size_t)s_written != req->content_len) {
		ESP_LOGE(TAG, "short upload: %lu of %lu bytes",
		         (unsigned long)s_written, (unsigned long)req->content_len);
		err = ESP_ERR_INVALID_SIZE;
	}
	if (err == ESP_OK) {
		err = esp_ota_end(handle);
	} else {
		esp_ota_abort(handle);
	}
	if (err == ESP_OK) {
		err = esp_ota_set_boot_partition(part);
	}

	ota_set_busy(false);
	if (err == ESP_OK) {
		ESP_LOGI(TAG, "image accepted (%lu bytes), rebooting shortly",
		         (unsigned long)s_written);
		httpd_resp_sendstr(req, "OK");
		s_done = true;
		return ESP_OK;
	}

	ESP_LOGE(TAG, "update failed: %s", esp_err_to_name(err));
	s_failed = true;
	httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
	                    "update failed");
	return ESP_FAIL;
}

static const httpd_uri_t s_uri_index = {
	.uri = "/",
	.method = HTTP_GET,
	.handler = page_get,
	.user_ctx = NULL,
};

static const httpd_uri_t s_uri_update = {
	.uri = "/update",
	.method = HTTP_POST,
	.handler = update_post,
	.user_ctx = NULL,
};

static const httpd_uri_t s_uri_connecttest = {
	.uri = "/connecttest.txt",
	.method = HTTP_GET,
	.handler = connecttest_get,
	.user_ctx = NULL,
};

static const httpd_uri_t s_uri_wpad = {
	.uri = "/wpad.dat",
	.method = HTTP_GET,
	.handler = wpad_get,
	.user_ctx = NULL,
};

static const httpd_uri_t s_uri_success = {
	.uri = "/success.txt",
	.method = HTTP_GET,
	.handler = success_get,
	.user_ctx = NULL,
};

static const httpd_uri_t s_uri_font = {
	.uri = "/rog.otf",
	.method = HTTP_GET,
	.handler = font_get,
	.user_ctx = NULL,
};

// Same probe list ExpressLRS serves from its root handler; these Hosts are
// domains, so page_get turns them into a redirect to the AP address.
static const httpd_uri_t s_uri_probes[] = {
	{ .uri = "/generate_204", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/gen_204", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/library/test/success.html", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/connectivity-check.html", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/check_network_status.txt", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/ncsi.txt", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/canonical.html", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/fwlink", .method = HTTP_GET, .handler = page_get },
	{ .uri = "/redirect", .method = HTTP_GET, .handler = page_get },
};

static esp_err_t wifi_init_once(void)
{
	esp_err_t err = esp_netif_init();
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_netif_init: %s", esp_err_to_name(err));
		return err;
	}

	err = esp_event_loop_create_default();
	if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
		ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
		return err;
	}

	s_netif = esp_netif_create_default_wifi_ap();
	if (!s_netif) {
		ESP_LOGE(TAG, "AP netif creation failed");
		return ESP_FAIL;
	}

	wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
	err = esp_wifi_init(&cfg);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
		return err;
	}
	err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "wifi storage: %s", esp_err_to_name(err));
		return err;
	}

	esp_err_t herr = esp_event_handler_register(
	    WIFI_EVENT, WIFI_EVENT_AP_START, wifi_event_handler, NULL);
	if (herr != ESP_OK) {
		ESP_LOGE(TAG, "event handler: %s", esp_err_to_name(herr));
		return herr;
	}

	s_inited = true;
	return ESP_OK;
}

bool ota_wifi_start(void)
{
	if (s_running) {
		return true;
	}
	if (!s_inited && wifi_init_once() != ESP_OK) {
		return false;
	}

	wifi_config_t ap = {0};
	strncpy((char *)ap.ap.ssid, OTA_WIFI_SSID, sizeof(ap.ap.ssid));
	ap.ap.ssid_len = (uint8_t)strlen(OTA_WIFI_SSID);
	strncpy((char *)ap.ap.password, OTA_WIFI_PASSWORD, sizeof(ap.ap.password));
	ap.ap.channel = 6;
	ap.ap.max_connection = 2;
	ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
	// PMF is negotiated opportunistically, and the resulting GCMP cipher
	// makes the Intel AX211 driver drop the link ~10 s after joining.
	// Pin CCMP and keep PMF optional to stay on the common WPA2 path.
	ap.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
	ap.ap.pmf_cfg.required = false;

	esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_wifi_set_mode: %s", esp_err_to_name(err));
		return false;
	}
	err = esp_wifi_set_config(WIFI_IF_AP, &ap);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "esp_wifi_set_config: %s", esp_err_to_name(err));
		return false;
	}
	// PMF optional is on by default and is negotiated with Windows, which
	// then upgrades the link to GCMP; the Intel AX211 driver drops a WPA2
	// GCMP link ~10 s after joining. This only works before esp_wifi_start.
	err = esp_wifi_disable_pmf_config(WIFI_IF_AP);
	if (err != ESP_OK) {
		ESP_LOGW(TAG, "disable pmf: %s", esp_err_to_name(err));
	}

	err = esp_wifi_start();
	if (err != ESP_OK && err != ESP_ERR_WIFI_STATE) {
		ESP_LOGE(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
		return false;
	}
	esp_wifi_set_ps(WIFI_PS_NONE);

	ota_set_busy(false);
	s_done = false;
	s_failed = false;
	s_written = 0;
	s_total = 0;

	httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
	hcfg.max_uri_handlers = 17;
	hcfg.stack_size = 6144;
	hcfg.lru_purge_enable = true;
	if (httpd_start(&s_httpd, &hcfg) != ESP_OK) {
		ESP_LOGE(TAG, "httpd_start failed");
		s_httpd = NULL;
		esp_wifi_stop();
		return false;
	}
	httpd_register_uri_handler(s_httpd, &s_uri_index);
	httpd_register_uri_handler(s_httpd, &s_uri_update);
	httpd_register_uri_handler(s_httpd, &s_uri_connecttest);
	httpd_register_uri_handler(s_httpd, &s_uri_wpad);
	httpd_register_uri_handler(s_httpd, &s_uri_success);
	httpd_register_uri_handler(s_httpd, &s_uri_font);
	for (size_t i = 0; i < sizeof(s_uri_probes) / sizeof(s_uri_probes[0]);
	     i++) {
		httpd_register_uri_handler(s_httpd, &s_uri_probes[i]);
	}
	httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, error_404);

	s_running = true;
	ESP_LOGI(TAG, "hotspot %s up, http://%s, heap %lu", OTA_WIFI_SSID,
	         OTA_WIFI_ADDR, (unsigned long)esp_get_free_heap_size());
	return true;
}

void ota_wifi_stop(void)
{
	if (s_httpd) {
		httpd_stop(s_httpd);
		s_httpd = NULL;
	}
	if (s_running) {
		esp_wifi_stop();
		s_running = false;
	}
	// Retire the DNS task and release its stack/socket. It notices the
	// stop flag within one 100 ms socket timeout.
	if (s_dns_started) {
		s_dns_stop = true;
		for (int i = 0; i < 25 && s_dns_started; i++) {
			vTaskDelay(pdMS_TO_TICKS(10));
		}
		if (s_dns_started) {
			ESP_LOGW(TAG, "dns task did not stop in time");
		}
	}
	ota_set_busy(false);
	s_done = false;
	s_failed = false;
	s_written = 0;
	s_total = 0;
	ESP_LOGI(TAG, "hotspot stopped");
}

bool ota_wifi_running(void)
{
	return s_running;
}

bool ota_wifi_busy(void)
{
	bool busy;
	portENTER_CRITICAL(&s_state_lock);
	busy = s_busy;
	portEXIT_CRITICAL(&s_state_lock);
	return busy;
}

bool ota_wifi_done(void)
{
	return s_done;
}

bool ota_wifi_take_failed(void)
{
	if (!s_failed) {
		return false;
	}
	s_failed = false;
	return true;
}

int ota_wifi_percent(void)
{
	if (!s_busy || s_total <= 0) {
		return -1;
	}
	uint32_t pct = (uint32_t)((uint64_t)s_written * 100u / (uint32_t)s_total);
	if (pct > 100u) {
		pct = 100u;
	}
	return (int)pct;
}
