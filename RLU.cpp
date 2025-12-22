// 前向声明
template<typename Key, typename Value> class KLruCache;

template<typename Key, typename Value>
class LruNode {
private:
    Key key_; // 键
    Value value_; // 值
    size_t accessCount_; // 访问次数
    std::weak_ptr<LruNode<Key, Value>> prev_; // 前驱，改为weak_ptr打破循环引用
    std::shared_ptr<LruNode<Key, Value>> next_; // 后继

public:
    LruNode(Key key, Value value)
        : key_(key)
        , value_(value)
        , accessCount_(1) 
    {}

    // 提供必要的访问器
    Key getKey() const { return key_; }
    Value getValue() const { return value_; }
    void setValue(const Value& value) { value_ = value; }
    size_t getAccessCount() const { return accessCount_; }
    void incrementAccessCount() { ++accessCount_; }

    friend class KLruCache<Key, Value>;
};


template<typename Key, typename Value>
class KLruCache : public KICachePolicy<Key, Value> {
public:
    using LruNodeType = LruNode<Key, Value>; // LRU节点类型别名
    using NodePtr = std::shared_ptr<LruNodeType>; // 节点智能指针类型别名
    using NodeMap = std::unordered_map<Key, NodePtr>; // 键到节点指针的哈希映射类型别名

    /**
     * @brief 构造函数，初始化LRU缓存
     * @param capacity 缓存的最大容量
     */
    KLruCache(int capacity) : capacity_(capacity) {
        initializeList();
    }

    /**
     * @brief 析构函数
     */
    ~KLruCache() override = default;

    /**
     * @brief 将键值对插入缓存中
     * @param key 要插入或更新的键
     * @param value 要插入或更新的值
     */
    void put(Key key, Value value) override {
        // 首先检查缓存容量是否有效
        if (capacity_ <= 0) {
            return;
        }
        // 在线程安全的环境下查找键是否存在
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if (it != nodeMap_.end()) {
            // 如果在当前容器中,则更新value,并调用get方法，代表该数据刚被访问
            updateExistingNode(it->second, value);
            return ;
        }
        // 添加新的键值对到缓存中
        addNewNode(key, value);
    }
    
    /**
     * @brief 根据键获取对应的值
     * @param key 要查找的键
     * @param value 用于存储找到的值的引用参数
     * @return 如果找到键则返回true，否则返回false
     */
    bool get(Key key, Value& value) override {
        // 加锁保护共享数据访问
        std::lock_guard<std::mutex> lock(mutex_);
        // 查找键对应的节点
        auto it = nodeMap_.find(key);
        if (it != nodeMap_.end()) {
            moveToMostRecent(it->second);
            value = it->second->getValue();
            return true;
        }
        return false;
    }

    /**
     * @brief 根据键获取对应的值
     * @param key 要查找的键
     * @return 返回与键关联的值，如果键不存在则返回默认构造的值
     */
    Value get(Key key) override {
        Value value{};
        get(key, value);
        return value;
    }

    /**
     * @brief 从数据结构中移除指定键对应的元素
     * @param key 要移除的元素的键值
     */
    void remove(Key key) {   
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if (it != nodeMap_.end()) {
            removeNode(it->second);
            nodeMap_.erase(it);
        }
    }

private:
    /**
     * @brief 初始化LRU链表
     */
    void initializeList() {
        // 创建首尾虚拟节点并建立双向连接，为LRU缓存提供哨兵节点支持。
        dummyHead_ = std::make_shared<LruNodeType>(Key(), Value());
        dummyTail_ = std::make_shared<LruNodeType>(Key(), Value());
        dummyHead_->next_ = dummyTail_;
        dummyTail_->prev_ = dummyHead_;
    }
    
    /**
     * @brief 更新已存在的节点值并将其移动到最近使用位置
     * @param node 指向需要更新的节点的智能指针
     * @param value 新的节点值
     */
    void updateExistingNode(NodePtr node, const Value& value) {
        node->setValue(value);
        moveToMostRecent(node);
    }

    /**
     * @brief 添加新节点到LRU缓存中
     * @param key 要添加的节点的键
     * @param value 要添加的节点的值
     */
    void addNewNode(const Key& key, const Value& value) {
        // 检查是否达到容量上限，如果达到则驱逐最近最少使用的节点
        if (nodeMap_.size() >= capacity_) {
            evictLeastRecent();
        }
        NodePtr newNode = std::make_shared<LruNodeType>(key, value);
        insertNode(newNode);
        nodeMap_[key] = newNode;
    }

    /**
     * @brief 将指定节点移动到最近使用位置 
     * @param node 指向需要移动的节点的指针
     */
    void moveToMostRecent(NodePtr node) {
        removeNode(node);
        insertNode(node);
    }

    /**
     * @brief 从链表中移除指定节点
     * @param node 要移除的节点指针
     */
    void removeNode(NodePtr node) {
        if (!node->prev_.expired() && node->next_) {
            auto prev = node->prev_.lock(); // 使用lock()获取shared_ptr
            prev->next_ = node->next_;
            node->next_->prev_ = prev;
            node->next_ = nullptr; // 清空next_指针，彻底断开节点与链表的连接
        }
    }

    /**
     * @brief 将指定节点插入到链表末尾
     * @param node 要插入的节点指针
     */
    void insertNode(NodePtr node) {
        node->next_ = dummyTail_;
        node->prev_ = dummyTail_->prev_;
        dummyTail_->prev_.lock()->next_ = node; // 使用lock()获取shared_ptr
        dummyTail_->prev_ = node;
    }

    /**
     * @brief 移除最近最不常用的节点
     */
    void evictLeastRecent() {
        NodePtr leastRecent = dummyHead_->next_;
        removeNode(leastRecent);
        nodeMap_.erase(leastRecent->getKey());
    }

private:
    int           capacity_; // 缓存容量
    NodeMap       nodeMap_; // 键到节点指针的哈希映射 
    std::mutex    mutex_; // 互斥锁
    NodePtr       dummyHead_; // 虚拟头结点
    NodePtr       dummyTail_; // 虚拟尾结点
};