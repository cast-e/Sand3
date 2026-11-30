#pragma once

#include <functional>
#include <mutex>
#include <nlohmann/json.hpp>
#include <queue>
#include <string>
#include <vector>

struct WorkshopItemClient {
	std::string id;
	std::string type;
	std::string title;
	std::string description;
	std::string author;
	std::string parent_set_id;
	std::string parent_set_title;
	int version = 1;
	std::string set_hash;
	std::string thumbnail_path;
	std::string user_id;
	std::string forked_from_id;
	std::string forked_from_title;
	std::string forked_from_author;
	int forked_from_version = 0;
	int forks_count = 0;
	int child_saves_count = 0;
	int child_stamps_count = 0;
	int file_size = 0;
	int likes_count = 0;
	int favorites_count = 0;
	int downloads_count = 0;
	bool is_liked = false;
	bool is_favorited = false;
	int is_private = 0;
	std::string created_at;
	nlohmann::json meta;
};

struct WorkshopItemVersion {
	int version = 1;
	int file_size = 0;
	std::string set_hash;
	std::string changelog;
	std::string created_at;
};

class WorkshopClient {
public:
	WorkshopClient() = delete;

	static void init();
	static void shutdown();
	static void update();

	static void set_base_url(const std::string& url);
	[[nodiscard]] static const std::string& get_base_url();

	[[nodiscard]] static std::string get_client_uuid();

	[[nodiscard]] static bool is_logged_in();
	[[nodiscard]] static const std::string& get_logged_in_username();
	[[nodiscard]] static const std::string& get_auth_token();
	static void set_auth_token(const std::string& token);
	static void login(const std::string& username, const std::string& password,
					  const std::function<void(bool success, const std::string& error)>& callback);
	static void register_user(const std::string& username, const std::string& password,
							  const std::function<void(bool success, const std::string& error)>& callback);
	static void check_auth(const std::function<void(bool success, const std::string& username)>& callback);
	static void logout();

	static void fetch_items(
		const std::string& type, const std::string& sort, const std::string& query,
		const std::function<void(bool success, const std::vector<WorkshopItemClient>& items, int total)>& callback);

	static void fetch_items(
		const std::string& type, const std::string& sort, const std::string& query, const std::string& author,
		bool favorites,
		const std::function<void(bool success, const std::vector<WorkshopItemClient>& items, int total)>& callback);

	static void fetch_items(
		const std::string& type, const std::string& sort, const std::string& query, const std::string& author,
		const std::function<void(bool success, const std::vector<WorkshopItemClient>& items, int total)>& callback) {
		fetch_items(type, sort, query, author, false, callback);
	}

	static void fetch_item(const std::string& id,
						   const std::function<void(bool success, const WorkshopItemClient& item)>& callback);

	static void check_item_exists(const std::string& id,
								  const std::function<void(bool exists, int http_status)>& callback);

	static void
	fetch_set_saves(const std::string& set_id,
					const std::function<void(bool success, const std::vector<WorkshopItemClient>& saves)>& callback);

	static void
	fetch_set_stamps(const std::string& set_id,
					 const std::function<void(bool success, const std::vector<WorkshopItemClient>& stamps)>& callback);

	static void fetch_item_versions(
		const std::string& item_id,
		const std::function<void(bool success, const std::vector<WorkshopItemVersion>& versions)>& callback);

	static void download_item(const std::string& id, const std::string& target_path,
							  const std::function<void(bool success, const std::string& path)>& callback);

	static void download_item_version(const std::string& id, int version, const std::string& target_path,
									  const std::function<void(bool success, const std::string& path)>& callback);

	static void download_thumbnail(const std::string& id, const std::string& target_path,
								   const std::function<void(bool success, const std::string& path)>& callback);

	static void toggle_like(const std::string& id,
							const std::function<void(bool success, bool is_liked, int count)>& callback);

	static void toggle_favorite(const std::string& id,
								const std::function<void(bool success, bool is_favorited, int count)>& callback);

	static void toggle_private(const std::string& id,
							   const std::function<void(bool success, int is_private)>& callback);

	static void submit_report(const std::string& id, const std::string& reason, const std::string& details,
							  const std::function<void(bool success, const std::string& message)>& callback);

	static void publish_item(
		const std::string& type, const std::string& title, const std::string& description, const std::string& author,
		const std::string& parent_set_id, const std::vector<uint8_t>& file_bytes, const std::string& file_ext,
		const std::string& meta_json, const std::string& set_hash, const std::string& thumbnail_data,
		const std::function<void(bool success, const std::string& created_id, const std::string& error)>& callback,
		const std::string& forked_from_id = "", int forked_from_version = 0, bool is_private = false);

	static void update_item(const std::string& id, const std::string& title, const std::string& description,
							int version, const std::string& changelog, const std::vector<uint8_t>& file_bytes,
							const std::string& file_ext, const std::string& meta_json, const std::string& set_hash,
							const std::string& thumbnail_data,
							const std::function<void(bool success, const std::string& error)>& callback,
							int is_private = -1);

	static void update_item_metadata(const std::string& id, const std::string& title, const std::string& description,
									 const std::string& meta_json,
									 const std::function<void(bool success, const std::string& error)>& callback,
									 int is_private = -1);

	static void delete_item(const std::string& id,
							const std::function<void(bool success, const std::string& error)>& callback);

	static void enqueue_main_thread(const std::function<void()>& cb);
	static void enqueue_task_completion(const std::function<void()>& cb);

private:
	static std::string base_url;
	static std::string client_uuid;
	static std::string auth_token;
	static std::string logged_in_username;
	static std::mutex callback_mutex;
	static std::queue<std::function<void()>> main_thread_callbacks;

	static std::string http_get(const std::string& url, int& out_status);
	static std::string http_post_json(const std::string& url, const std::string& json_body, int& out_status);
	static std::string http_put_json(const std::string& url, const std::string& json_body, int& out_status);
	static std::string http_delete(const std::string& url, int& out_status);
	static bool http_download_file(const std::string& url, const std::string& dest_path);
};