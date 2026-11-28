# Final Project Design Log
**Author:** UisteanAnderson · **P2 code used:** instructor_reference · **P3 code used:** instructor_reference
**Tools used:** I used the instructor's reference implementations for P2 and P3 (configured with -DUSE_P2_REFERENCE=ON -DUSE_P3_REFERENCE=ON). I used Claude to check my search algorithms and walk me through graph navigation, I also used gemini to help with using the terminal.


<!-- 700–1,000 words. An argument, not a diary: say what you decided, what
     you rejected, and what evidence backs it up. Paste the numbers your
     tests print. Delete these comments before submitting. -->

## 1. LRU cache: why get and put are O(1)
<!-- List every pointer change in (a) a get() hit on a middle node and
     (b) a put() that evicts. Then argue O(1). -->

Both get() and put() were implemented using an unordered_map<Key, Node*> paired with a doubly linked list, where the head is the most recently used node and the tail is the least recently used node.
When a get() call hits a node in the middle of the list, it first performs a map lookup without changing any pointers. Next, it unlinks the node by updating its neighbors to point to each other (n->prev->next = n->next and n->next->prev = n->prev). Finally, it pushes the node to the front of the list by setting the current head's previous pointer to the node, setting the node's previous pointer to null, setting the node's next pointer to the old head, and updating the head pointer to the node. Because the accessed node was in the middle, the tail pointer remains untouched. 
When put() requires an eviction, it selects the tail node as the victim and unlinks it, setting the second-to-last node's next pointer to null and updating tail. It then erases the victim's key from the map, deletes the node, and increments the eviction counter. Finally, the new node is pushed to the front of the list and its address is saved in the map (head->prev = node, node->prev = null, node->next = old head, head = node). Every step in both functions is either an expected O(1) hash lookup or a fixed number of pointer updates, never traversing the list.

## 2. Heap and top_k
<!-- Why is top_k O(n log k)? One measurement against a full sort. -->
The top_k function uses a min-heap of at most k items, where index 0 holds the weakest of the best items seen so far. The algorithm loops through the input list of n items in O(n) steps, comparing each item to index 0. If the input item is worse, it skips it in O(1) time. If it is better, it pops the weakest item, pushes the new item, and restores the heap property in O(log(k)) time. Thus, the worst-case runtime--such as ascending input where every item causes a replacement--is O(n * log(k)). However, replacements are rare on random data, keeping typical runtime close to O(n).
In my benchmark with 100,000 random integers and k = 10, top_k finished in 17.892 ms compared to 123.112 ms for std::sort (nearly 7x faster). Counting comparisons, top_k used 100,657 comparisons while std::sort uses roughly n*log_2(n)= 1.7 million. Even on ascending input, top_k used 693,715 comparisons, staying well below a full sort.

## 3. BST height
<!-- Your printed heights for ids 1..1000 inserted in order vs. shuffled.
     Why do sequential ids degenerate the tree, what does it do to find(),
     and what would fix it? -->
Since my BST is not self-balancing, inserting IDs 1 through 1000 in sequential order produced a height of 1000, making a linked list since every new ID went to the right child. Inserting the same IDs in random order resulted in a height of 21. Calling find() on the degenerated BST takes O(n) time (n=1000), whereas the shuffled BST takes at most 21 steps. Implementing a self-balancing AVL tree would keep the height near 1.44 log2(n) which is roughly 10 to 14 operations for n = 1000, nearly twice as fast as the random-order BST.

## 4. Three colors in DFS
<!-- Why gray and black must be different. Give a small graph where a
     visited/not-visited DFS would report a cycle that is not there. -->
The Three-color DFS I made per the instructions uses white, gray, and black to track node states. White means unvisited, gray means the node is on the active recursion path while its descendants are still being explored, and black means the node and all its descendants are completely finished. A two-color system would falsely detect cycles on directed acyclic graphs. For example, in a diamond-shaped graph with edges a->b, a->c, b->d, and c->d, starting DFS at a visits b and then d, turning d black when finished. When traversal later reaches d through c, a two-state visited check would falsely flag a cycle, even though d is simply reachable via two paths. With three colors, d is black and safely skipped. A true cycle is detected only when an edge leads to a gray node, proving the search loops back to an active ancestor.

## 5. Inverted index vs. linear scan
<!-- Your timing table at 100 / 1,000 / 5,000 documents, and what the trend
     shows. -->
My benchmark query times showed: 
| documents | index (ms/query) | linear (ms/query) |
|---|---|---|
| 100 |0.0782 ms |7.5151 ms |
| 1,000 | 0.3992 ms| 78.7437 ms|
| 5,000 | 1.9013 ms| 393.7530 ms|

Both approaches slow down as document count grows, but they scale differently. Linear scan re-tokenizes every document on each query, so increasing the dataset by 50x increases query time by about 52x. The inverted index only reads posting lists for the query words, so its time grew by only about 24x. As a result, the index's speed advantage widened from roughly 96x at 100 documents to about 207x at 5,000 documents.

## 6. Threat model
<!-- 3–5 sentences: what does the default policy chain defend against, and
     what does it NOT? (Hint: python3 is on the allowlist.) -->
The security chain enforces four guardrails: it blocks shell metacharacters (;, |, &, backticks, $(, >, and <) plus sudo in arguments, it denies any program not on the allowlist, prompts the user before running sensitive allowed tools (git, make, g++, and python3), and enforces a rate limit of 5 commands per minute. Together, these prevent command chaining, unauthorized executables, and runaway command loops.
However, the model is not perfect. First, allowed tools have no execution boundaries once approved: python3, g++, and make can run arbitrary code, and utilities like cat and ls have no path restrictions, allowing reads outside the project folder. The security depends on the user carefully reading confirmation prompts; blindly approving prompts causes a security breach.

## 7. What I would design differently
To make my program more reliable, I would rewrite the BST's recursive height calculation and destructor to be iterative so an unusually deep tree cannot trigger a stack overflow.

